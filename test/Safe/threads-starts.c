// RUN: %weavec_cc -fweavec-safe -Xclang -verify -c %s -o %t.o
// RFC 0067 §4 to §6: what a thread is given in safe C.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct sum {
  const int *WEAVEC_BORROWED WEAVEC_COUNTED_BY(n) data;
  size_t n;
  long total;
};
static void *add(void *arg) {
  struct sum *s = arg;
  for (size_t i = 0; i < s->n; i++)
    s->total += s->data[i];
  return NULL;
}

// Lent: the function keeps off it until the thread was joined.
long lends(const int *WEAVEC_COUNTED_BY(n) data, size_t n) {
  struct sum s = {.data = data, .n = n};
  pthread_t t;
  if (pthread_create(&t, NULL, add, &s) != 0)
    return -1;
  pthread_join(t, NULL);
  return s.total;
}
long early(void) {
  struct sum s = {.n = 0};
  pthread_t t;
  if (pthread_create(&t, NULL, add, &s) != 0) // expected-note {{it was lent to the thread that was started here: join the thread before this}}
    return -1;
  long total = s.total; // expected-error {{'s' is used while a thread still has it [weavec-safe:thread-lent]}}
  pthread_join(t, NULL);
  return total;
}
int leaves(int stop) {
  struct sum s = {.n = 0};
  pthread_t t;
  if (pthread_create(&t, NULL, add, &s) != 0) // expected-note {{the thread was started with it here: join it before each return}}
    return -1;
  if (stop)
    return 0; // expected-error {{returning while a thread may still use 's'}}
  pthread_join(t, NULL);
  return 1;
}
void detaches(void) {
  struct sum s = {.n = 0};
  pthread_t t;
  if (pthread_create(&t, NULL, add, &s) != 0) // expected-note {{join it, or give it a block of its own}}
    return;
  pthread_detach(t); // expected-error {{'s' is lent to a thread that nobody will join}}
}

// One element of an array for each thread.
long each(const int *WEAVEC_COUNTED_BY(n) data, size_t n) {
  pthread_t threads[4];
  struct sum parts[4];
  int started = 0;
  for (int i = 0; i < 4; i++) {
    parts[i] = (struct sum){.data = data, .n = n / 4};
    if (pthread_create(&threads[i], NULL, add, &parts[i]) != 0)
      break;
    started++;
  }
  long total = 0;
  for (int i = 0; i < started; i++) {
    pthread_join(threads[i], NULL);
    total += parts[i].total;
  }
  return total;
}

// Given: the block is the thread's.
struct conn {
  int fd;
};
static void *serve(void *WEAVEC_OWNED arg) {
  struct conn *c = arg;
  free(c);
  return NULL;
}
int gives(int fd) {
  struct conn *c = malloc(sizeof *c);
  if (c == NULL)
    return -1;
  c->fd = fd;
  pthread_t t;
  if (pthread_create(&t, NULL, serve, c) != 0) { // expected-note {{moved here}}
    free(c); // (It was not started: the block is still this function's.)
    return -1;
  }
  pthread_detach(t);
  return c->fd; // expected-error {{'c' is used after it was moved to 'pthread_create' [weavec-safe:owner-moved]}}
}

// What the thread and others could use at once.
struct view {
  int *place;
};
static void *look(void *arg) {
  (void)arg;
  return NULL;
}
void sends(struct sum *mine) {
  pthread_t t;
  struct view v = {NULL};                       // expected-note@-8 {{own what it points to ('WEAVEC_OWNED'), give its struct a lock, or make it a pointer to 'const'}}
  if (pthread_create(&t, NULL, look, &v) == 0) // expected-error {{the thread cannot have 'place' in what it is given: this thread may go on using what that 'int *' points to [weavec-safe:thread-send]}}
    pthread_join(t, NULL);
  if (pthread_create(&t, NULL, look, mine) == 0) // expected-error {{the thread is given 'mine', which this function does not have for itself}} expected-note {{lend it a local}}
    pthread_join(t, NULL);
}
void unnamed(void *(*run)(void *)) {
  pthread_t t;
  if (pthread_create(&t, NULL, run, NULL) == 0) // expected-error {{the thread runs a function that the call does not name [weavec-safe:not-modeled]}} expected-note {{name it}}
    pthread_join(t, NULL);
}

// A struct that holds its threads. What only the function that starts them and
// the one that ends them use needs no lock.
struct pool {
  pthread_mutex_t lock;
  long done;
  pthread_t threads[4];
  int started;
};
static void *work(void *arg) {
  struct pool *p = arg;
  pthread_mutex_lock(&p->lock);
  p->done++;
  pthread_mutex_unlock(&p->lock);
  return NULL;
}
static void pool_free(struct pool *WEAVEC_OWNED p) {
  for (int i = 0; i < p->started; i++)
    pthread_join(p->threads[i], NULL);
  pthread_mutex_destroy(&p->lock);
  free(p);
}
struct pool *WEAVEC_OWNED pool_new(void) {
  struct pool *p = calloc(1, sizeof *p);
  if (p == NULL)
    return NULL;
  if (pthread_mutex_init(&p->lock, NULL) != 0) {
    free(p);
    return NULL;
  }
  for (int i = 0; i < 4; i++) {
    if (pthread_create(&p->threads[i], NULL, work, p) != 0) {
      pool_free(p);
      return NULL;
    }
    p->started++;
  }
  return p;
}
void pool_drop(struct pool *WEAVEC_OWNED p) { // expected-note {{join them first, on every path to this}}
  free(p); // expected-error {{'p' is released, and the threads whose handles are in 'p' may still use it}}
}

// Two threads that only read what they are given, and so may this function.
struct plan {
  int turns;
  const char *name;
};
static void *follow(void *given) {
  struct plan *plan = given;
  int n = 0;
  for (int i = 0; i < plan->turns; i++)
    n += plan->name[0] != '\0';
  printf("%d\n", n);
  return NULL;
}
int bothRead(void) {
  struct plan plan = {3, "x"};
  pthread_t a, b;
  if (pthread_create(&a, NULL, follow, &plan) != 0)
    return 1;
  if (pthread_create(&b, NULL, follow, &plan) != 0) {
    pthread_join(a, NULL);
    return 1;
  }
  const int turns = plan.turns;
  pthread_join(a, NULL);
  pthread_join(b, NULL);
  plan.turns = 0;
  return turns;
}
int changesPlan(void) {
  struct plan plan = {3, "x"};
  pthread_t a;
  if (pthread_create(&a, NULL, follow, &plan) != 0) // expected-note {{the thread that was started here is given a pointer to it: join the thread before this, or give it a copy}}
    return 1;
  plan.turns = 4; // expected-error {{'plan' is changed while a thread may still read it [weavec-safe:thread-lent]}}
  pthread_join(a, NULL);
  return 0;
}
int leavesPlan(void) {
  struct plan plan = {3, "x"};
  pthread_t a;
  if (pthread_create(&a, NULL, follow, &plan) != 0) // expected-note {{the thread was started with it here: join it before each return}}
    return 1;
  return 0; // expected-error {{returning while a thread may still use 'plan'}}
}
// What `counts` points to is this function's caller's, whatever `n` is.
struct work {
  int *WEAVEC_BORROWED counts; // expected-note {{own what it points to ('WEAVEC_OWNED'), give its struct a lock, or make it a pointer to 'const'}}
  int n;
};
static void *count(void *given) {
  struct work *work = given;
  work->counts[work->n]++;
  return NULL;
}
int counts(int *shared) {
  struct work work = {shared, 1};
  pthread_t thread;
  if (pthread_create(&thread, NULL, count, &work) != 0) // expected-error {{the thread cannot have 'counts' in what it is given}}
    return 1;
  return pthread_join(thread, NULL);
}
// expected-note@* {{explains this rule}}
