---
title: Threads in C
description: Start threads from Safe C with pthread_create or thrd_create, guard data with a mutex, and share globals, with data races found when the program compiles.
lead: A Safe C function may start a thread. The compiler checks what the thread is given, that each lock is held where it has to be, and which globals two threads can reach.
keywords: [pthread, pthread_create, mutex, data race, thrd_create, WEAVEC_LOCKED, WEAVEC_UNSHARED]
---

<!-- since 0.26.0 -->

Version %VERSION% has no rules for threads in C. A safe function there may not start one.

<!-- /since -->

Write threads the way C programs do, with `pthread_create` or C11's `thrd_create`. Then run `weavec fix`: it writes the annotations that this page mentions where it can see that they are right. What is left are the errors to think about.

## A struct and its lock

Put the lock into the struct whose members it guards. A struct with one `pthread_mutex_t`, `pthread_rwlock_t`, `pthread_spinlock_t` or `mtx_t` is safe to share between threads, and the compiler checks that its other members are only used while the lock is held:

```c accepted
struct job {
  struct job *WEAVEC_OWNED next;
  int id;
};
struct queue {
  pthread_mutex_t lock;
  pthread_cond_t changed;
  struct job *WEAVEC_OWNED head;
  bool closed;
};

void queue_push(struct queue *q, struct job *WEAVEC_OWNED job) {
  pthread_mutex_lock(&q->lock);
  job->next = q->head;
  q->head = job;
  pthread_cond_signal(&q->changed);
  pthread_mutex_unlock(&q->lock);
}

struct job *WEAVEC_OWNED queue_pop(struct queue *q) {
  pthread_mutex_lock(&q->lock);
  while (q->head == NULL && !q->closed)
    pthread_cond_wait(&q->changed, &q->lock);
  struct job *job = q->head;
  if (job != NULL) {
    q->head = job->next;
    job->next = NULL;
  }
  pthread_mutex_unlock(&q->lock);
  return job;
}
```

You declare nothing about which member needs the lock. All of them do, except atomics, `const` members, and members that nothing changes once other threads have the object, such as a size or a name that is set when the queue is made. If the struct is in a header, [`weavec check`](/reference/weavec/) and the link look at every file that changes it.

A struct needs no lock of its own if each of its members is safe in this way. A server with a port, a queue that has a lock and an atomic counter may be given to every thread as it is.

A pointer into what the lock guards is good until the lock is given back. `pthread_cond_wait` gives it back too. After that, use a copy, or take the block out and own it, as `queue_pop` does. Anything else is [`stale-borrow`](/reference/rules/stale-borrow/).

The queue may be linked both ways, or be one of [`<weavec/queue.h>`](/guides/safe-c/ownership/#the-lists-of-sysqueueh). `job->prev = q->tail;` then stores a pointer that needs the lock in a job of your own, so put the job into the queue before you give the lock back.

Two annotations say what a helper expects from its callers:

| Parameter                         | Meaning                                                                                                   |
| --------------------------------- | --------------------------------------------------------------------------------------------------------- |
| `struct queue *WEAVEC_LOCKED q`   | The caller holds the lock of `*q`                                                                         |
| `struct queue *WEAVEC_UNSHARED q` | No other thread has `*q`. A function that makes or destroys the lock needs this, and `weavec fix` adds it |

A `static` function that takes a lock for its caller, or gives it back, needs neither. The compiler reads its body.

A helper that links one of the nodes, `static void unlink(struct table *WEAVEC_LOCKED t, struct entry *WEAVEC_ESCAPES e)`, takes the node as `WEAVEC_ESCAPES`. Its callers give it one that they found in the table while they hold the lock.

## Give a thread something to work on

`pthread_create` takes one pointer. There are three things that it may point to.

**A local, until you join the thread.** This is for work that is split up. Give each thread a struct of its own, and read the results after the join:

```c accepted
struct part {
  const int *in;
  size_t n;
  long total;
};

static void *sum_part(void *given) {
  struct part *part = given;
  for (size_t i = 0; i < part->n; i++)
    part->total += part->in[i];
  return NULL;
}

int main(void) {
  static const int numbers[400] = {1, 2, 3};
  struct part parts[4] = {0};
  pthread_t threads[4];
  size_t started = 0;
  for (; started < 4; started++) {
    parts[started] = (struct part){&numbers[100 * started], 100, 0};
    if (pthread_create(&threads[started], NULL, sum_part, &parts[started]) != 0)
      break;
  }
  for (size_t i = 0; i < started; i++)
    pthread_join(threads[i], NULL);
  long total = 0;
  for (size_t i = 0; i < started; i++)
    total += parts[i].total;
  printf("%ld\n", total);
  return 0;
}
```

Until the join the local belongs to the thread, and using it is [`thread-lent`](/reference/rules/thread-lent/). If the thread only reads it, you can read it too, and give it to other threads.

**Parts of one array.** What the struct points to is lent with it, so several threads can each write a part. Say in the struct how long the part is:

```c accepted
struct range {
  int *WEAVEC_BORROWED WEAVEC_COUNTED_BY(n) data;
  size_t n;
};

static void *clear(void *given) {
  struct range *range = given;
  for (size_t i = 0; i < range->n; i++)
    range->data[i] = 0;
  return NULL;
}

void clear_all(int *WEAVEC_COUNTED_BY(n) data, size_t n) {
  struct range left = {data, n / 2};
  struct range right = {data + n / 2, n - n / 2};
  pthread_t thread;
  if (pthread_create(&thread, NULL, clear, &left) != 0) {
    clear(&left);
    clear(&right);
    return;
  }
  clear(&right);
  pthread_join(thread, NULL);
}
```

The program compares the parts when it starts a thread and when it calls `clear`, and stops with [`overlap-while-shared`](/reference/reports/#overlap-while-shared) if two of them overlap and one is written. A pointer to `const` is only read, and may overlap others that are only read.

**Something that both may use.** That is a struct with a lock, or one whose members are atomic. It has to outlive the thread, so a local is joined first here too.

**A block of its own.** Declare the thread's parameter `void *WEAVEC_OWNED`. The thread then frees it, and you can detach the thread:

```c accepted
struct connection {
  int fd;
};

static void *serve(void *WEAVEC_OWNED given) {
  struct connection *c = given;
  printf("serving %d\n", c->fd);
  free(c);
  return NULL;
}

int accept_one(int fd) {
  struct connection *c = malloc(sizeof *c);
  if (c == NULL)
    return -1;
  c->fd = fd;
  pthread_t thread;
  if (pthread_create(&thread, NULL, serve, c) != 0) {
    free(c);
    return -1;
  }
  return pthread_detach(thread);
}
```

If a struct contains a plain pointer, both threads could change what it points to. That is [`thread-send`](/reference/rules/thread-send/), and the note names the member. Own it with `WEAVEC_OWNED`, make it a pointer to `const`, or give the thread a struct with a lock.

A pointer to `const` may lead to a whole graph: symbols that point to their sections, or a tree whose nodes point to their parents. The threads read it, and `weavec check` and the link make sure that no function a thread runs [changes an object of those types](/reference/rules/thread-share/#what-threads-read).

## A pool

A struct that holds the handles of its own threads may be returned while they run. Before it is freed, a call has to join them:

```c accepted
struct pool {
  pthread_mutex_t lock;
  pthread_cond_t changed;
  int waiting;
  bool stop;
  int started;
  pthread_t threads[4];
};

static void *worker(void *given) {
  struct pool *pool = given;
  pthread_mutex_lock(&pool->lock);
  while (!pool->stop || pool->waiting > 0) {
    if (pool->waiting > 0)
      pool->waiting--;
    else
      pthread_cond_wait(&pool->changed, &pool->lock);
  }
  pthread_mutex_unlock(&pool->lock);
  return NULL;
}

void pool_free(struct pool *WEAVEC_OWNED pool) {
  if (pool == NULL)
    return;
  pthread_mutex_lock(&pool->lock);
  pool->stop = true;
  pthread_cond_broadcast(&pool->changed);
  pthread_mutex_unlock(&pool->lock);
  for (int i = 0; i < pool->started; i++)
    pthread_join(pool->threads[i], NULL);
  pthread_cond_destroy(&pool->changed);
  pthread_mutex_destroy(&pool->lock);
  free(pool);
}

struct pool *WEAVEC_OWNED pool_new(void) {
  struct pool *pool = calloc(1, sizeof *pool);
  if (pool == NULL)
    return NULL;
  pthread_mutex_init(&pool->lock, NULL);
  pthread_cond_init(&pool->changed, NULL);
  for (; pool->started < 4; pool->started++)
    if (pthread_create(&pool->threads[pool->started], NULL, worker, pool) != 0) {
      pool_free(pool);
      return NULL;
    }
  return pool;
}
```

What you give the pool to keep, such as a struct of options, is lent to it until you free it. Say so with `WEAVEC_ESCAPES`, and change the struct before `pool_new` or after `pool_free`:

```c rejected thread-lent
struct options {
  int limit;
};
struct pool {
  pthread_mutex_t lock;
  const struct options *options;
};
struct pool *WEAVEC_OWNED pool_new(const struct options *WEAVEC_ESCAPES options);
void pool_free(struct pool *WEAVEC_OWNED pool);

void run(void) {
  struct options options = {10};
  struct pool *pool = pool_new(&options);
  options.limit = 20; // the pool's threads may be reading it
  if (pool != NULL)
    pool_free(pool);
}
```

The compiler does not count the threads. If one still runs when the pool is freed, the program stops with [`release-while-shared`](/reference/reports/#release-while-shared) before the memory is used again.

A pool that runs any job takes it as `void *WEAVEC_OWNED`. What is in the job is checked where you submit it, as it is for `pthread_create`, also if the pool is in another file: see [a job for a pool](/reference/rules/thread-send/#a-job-for-a-pool).

## Globals

A global that only the first thread uses needs nothing. The compiler works out which functions a thread may run, and looks at the globals that those use.

**A lock beside the data.** If a `static` global is changed under a `static` lock, it needs that lock everywhere else in the file too. The place that forgot it is the error ([`lock-held`](/reference/rules/lock-held/)):

```c accepted
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static long served;

static void *serve(void *unused) {
  (void)unused;
  pthread_mutex_lock(&lock);
  served++;
  pthread_mutex_unlock(&lock);
  return NULL;
}
long served_so_far(void) {
  pthread_mutex_lock(&lock);
  const long now = served;
  pthread_mutex_unlock(&lock);
  return now;
}
int start(pthread_t *thread) {
  return pthread_create(thread, NULL, serve, NULL);
}
```

**Options.** `main` may set a global before it starts the threads that read it. No lock is needed, because nothing changes it while they run. The compiler finds a change between the start and the join in one function. Everywhere else the program checks when it runs, and stops with [`use-while-shared`](/reference/reports/#use-while-shared) if a thread is running.

**A table that is computed once.** Fill it in a function that `pthread_once` or `call_once` calls, and make that call before each use.

**Everything else** is `_Atomic`, `const` or `_Thread_local`, or goes into a struct with a lock. A global that several files use needs one of these too, unless it is an option: declare it in a header that each of them includes. [`weavec check`](/reference/weavec/) follows threads from one file into another.

## Take what a thread returns

A thread can leave its result in the struct that it was given. It can also return a block. Declare the function `static void *WEAVEC_OWNED work(void *given)`, and take the block where you join the thread. It is yours to release:

```c accepted
static void *WEAVEC_OWNED count(void *given) {
  const int *n = given;
  long *sum = calloc(1, sizeof *sum);
  if (sum != NULL)
    for (int i = 0; i < *n; i++)
      *sum += i;
  return sum;
}

long total(int n) {
  pthread_t thread;
  if (pthread_create(&thread, NULL, count, &n) != 0)
    return -1;
  void *result = NULL;
  pthread_join(thread, &result);
  const long *sum = result;
  const long value = sum == NULL ? -1 : *sum;
  free(result);
  return value;
}
```

A small number needs no block. `(void *)(intptr_t)i` may be the argument or the result of a thread, if the other side only reads it as a number.

`pthread_exit(result)` follows the same rules as `return result` in the thread's function. In `main`, `pthread_exit(NULL)` ends `main`'s locals while other threads run, so it is an error if one of them was lent a local.

## What is not checked

- Deadlock, except for taking a lock that is already held.
- Races that are not data races, such as testing under one lock and acting under the next.
- Lock-free structures. An atomic pointer to a plain struct is rejected; keep such code in a [`WEAVEC_GUARDED` function](/guides/unsafe/).
- What guarded code does with threads.
- Whether two parameters of a function that starts a thread point to the same memory.
