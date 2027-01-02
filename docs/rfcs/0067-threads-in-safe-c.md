# RFC 0067: Threads in safe C

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-26
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Carries out what
  [RFC 0046](0046-thread-safety.md) left out of C (its D5 and §10): a safe C
  function may start a thread. Uses the vocabulary and the four rules of that
  RFC. Extends [RFC 0043](0043-ownership.md) §5 (what ends a borrow) and
  [RFC 0058](0058-no-reuse-while-referenced.md) (the release of a marked
  block). Adds two annotations and one report kind.

## Summary

A safe C function that calls `pthread_create` was `not-modeled`: the threaded
part of a C program was written in functions that nothing checks, or in C++.
Now it is checked, by three ideas:

- **A lock guards the struct it is in.** The other members of a struct with a
  `pthread_mutex_t` are used only while the function holds that lock. What they
  point to stays behind when the lock is given back.
- **What a thread is given is shared, given away or lent.** A pointer to a
  struct with a lock may be shared. A block that the thread owns is its own. A
  local struct is lent: the function keeps off it until it has joined the
  thread.
- **A global that two threads reach** is atomic, `const`, `_Thread_local`, a
  struct with a lock, used under one lock of the file, set by `pthread_once`, or
  changed only while no thread runs.

```c
struct queue {
  pthread_mutex_t lock;
  pthread_cond_t ready;
  struct job *WEAVEC_OWNED head;
  bool closed;
};

void queue_push(struct queue *q, struct job *WEAVEC_OWNED j) {
  pthread_mutex_lock(&q->lock);
  j->next = q->head;
  q->head = j;
  pthread_cond_signal(&q->ready);
  pthread_mutex_unlock(&q->lock);
}

int queue_length(struct queue *q) {
  return count(q->head);        // error: 'q->lock' is not held here
}
```

Nothing is declared of which lock guards what, so nothing can be forgotten: a
global that is used under a lock in one place is an error without it in another.
A
helper that is called with the lock held says `WEAVEC_LOCKED` on its parameter,
and one that needs the object for itself (it initializes or destroys the lock)
says `WEAVEC_UNSHARED`. `weavec fix` writes both where the calls show them.

## Motivation

A server, a build tool, a database and a video encoder all start threads. A
team that rewrites one into Rust gets `Send`, `Sync` and `Mutex<T>`, and the
agent that writes the code gets an error where it forgot the lock. RFC 0046 gave
that to C++. C was left out for two reasons: the argument of a thread is a
`void *`, and C programs keep their state in globals.

The first has gone. Since RFC 0054 a `void *` that is converted to a struct asks
the runtime whether that struct is there, so `struct queue *q = arg;` in the
thread is as good as a typed parameter. Since RFC 0043 a pointer in C says
whether it owns, which C++'s kinds had to find out. The second is smaller than
it looked: a global that only the main thread's functions name needs nothing,
and that is most of them, once somebody asks which functions a thread runs.

What was left was the larger price. Three trials converted or wrote C programs
until the compiler was silent, and none could have had a thread. The error for
one said to write "the threaded part in safe C++", which is not an answer to
someone who is writing C.

## Soundness

### The guarantee

For a program that meets K-A1 to K-A4:

- **(K1) A locked member is used under its lock.** A safe function reads, writes
  or takes the address of a locked member of an object only while it holds that
  object's lock, or while no other thread has the object: it is a local that no
  thread was given, a block that the function made or owns, or a
  `WEAVEC_UNSHARED` parameter.
- **(K2) Nothing leaves a lock but by value or by owner.** A pointer into what a
  lock guards is not used after the lock was given back, nor is it stored
  outside the object. A block that was taken out of the object is the
  function's.
- **(K3) What crosses into a thread is safe to share, given away or lent.**
- **(K4) What is lent is used by one side.** From the start of a thread to its
  join, the function that lent it a local does not use the local.
- **(K5) A global that two threads reach is safe to share**, or each use of it in
  the file shows that two never meet (§7).
- **(K6) An object outlives the threads it was given to**, or the program stops
  with a report (`release-while-shared`) before the object's memory is anything
  else.

(K1) to (K5) are decided when the program compiles; (K5) across files, when
`weavec check` or a link sees them together. (K6) is decided when it compiles
where one function starts the thread and joins it, and when the program runs
elsewhere. So is the part of (K5) that rests on no thread running
(`use-while-shared`).

O-A3 ("no other thread moves, releases or replaces an owner while a safe
function uses it") and S-A3 (one thread at a time for a tagged union) stop being
assumptions about safe C code.

### Assumptions

| | Assumption |
| --- | --- |
| **K-A1** | Code that is not safe gives no other thread an object that safe code does not share, and uses what safe code shares under its lock. |
| **K-A2** | What a thread reads through a pointer to `const` is not written while it runs. A function that starts the thread is checked for it (§5); who else may write is not known. |
| **K-A3** | A pointer that is not an owner, in an object of a type that a lock guards, to another object of such a type (`prev`, `parent`, `tail`), points into what the same lock guards. |
| **K-A4** | A library function with state of its own that the table does not mark is not called by two threads at once. |

What K-A2 and K-A3 leave open is a data race, not a use of memory that is gone:
a block that is read by a stale pointer is of its own type (RFC 0045), and is
not reused while a pointer in memory leads to it (RFC 0058).

### Bugs deliberately not caught

- Deadlock by the order of two locks. Taking a lock twice, and returning while
  it is held, are errors, since C has no destructor that would give it back.
- Races that are not data races, as in RFC 0046.
- Signal handlers (RFC 0051).

### Accepted rejections

- **A lock that is neither beside its data nor in its file.** A global that
  other files can name, and that threads change, goes into one struct with its
  lock. So does a struct with two locks: each lock gets a struct of its own.
- **A part of an array that nothing measures**: threads that write parts of one
  array say how much each has, with a count beside the pointer (amendment 14);
  or this thread's part, used in the function that starts the thread: it goes to
  a function in such a struct too.
- **Lock-free structures**: an atomic pointer to a plain struct is not safe to
  share. That is a `WEAVEC_GUARDED` function's work.

## Detailed design

### 1. The table

The table names C's types by their typedefs, as it names C++'s classes:

```text
type pthread_mutex_t : lock;      type pthread_cond_t : shareable;
type pthread_rwlock_t : lock;     type cnd_t : shareable;
type pthread_spinlock_t : lock;   type sem_t : shareable;
type mtx_t : lock;                type pthread_t : thread;
```

A function's row says what it does with a lock or a thread, by the argument:

```text
clause ::= ... | 'locks' '(' aN [ ',' 'shared' ] ')' | 'trylocks' '(' ... ')'
         | 'unlocks' '(' aN ')' | 'waits' '(' aN ')'
         | 'spawns' '(' aHANDLE ',' aFUNCTION ',' aARGUMENT ')'
         | 'joins' '(' aN ')' | 'detaches' '(' aN ')'
         | 'makeslock' '(' aN ')' | 'once' '(' aN ')'
```

`pthread_cond_wait` `waits(a2)`: it gives the lock back and takes it again.
`pthread_mutex_init` and `pthread_mutex_destroy` are `makeslock(a1)`.

### 2. Kinds of types

- A **locked struct** has exactly one member that the table calls a `lock`. Its
  **locked members** are the others, but those that are safe to share by
  themselves, that are declared `const`, and that are `thread` handles (§6).
- A type is **shareable** if it is `_Atomic` of a scalar that is not a pointer to
  something plain, a type that the table calls `lock` or `shareable`, an array of
  a shareable type, or a struct each of whose members is shareable, `const` with
  a frozen type, or a locked member of a sendable type.
- A type is **frozen** if an object of it that is reached through `const` is not
  written: scalars, and structs and arrays of them, owners of frozen types, and
  pointers to `const` or to what is shareable.
- A type is **sendable** if it is a scalar, a pointer to a function, an owner of
  a sendable type, a pointer to a shareable type, a pointer to `const` of a
  frozen type, or a struct or an array of sendable types. A pointer that is not
  an owner is sendable too if what it points to is of a type that the object
  owns some of (K-A3).

A `void *` is not sendable, unless it is what a thread start is given.

### 3. Locks

A function **holds** the lock of an object from a call that `locks` it, on every
path, to one that `unlocks` it. The object is named: `q`, `s->queue`,
`table->shards[i]`; a change of a variable in the name ends what the function
knows of it. After a call that `trylocks`, it holds the lock where the result was
found to be zero (`thrd_success`).

- **`lock-held`** is reported for a use of a locked member of an object whose
  lock is not held (K1); for a write, or a borrow that can write, where the lock
  is held `shared` (`pthread_rwlock_rdlock`); for a lock that is taken while it
  is held; for one that is given back and is not held; and for a `return` while a
  lock is held that the function took.
- **What is not shared.** A local struct, until a thread is given it or its
  address is kept; a block, from the call that made it or the parameter that is
  `WEAVEC_OWNED`, `WEAVEC_DROPS` or `WEAVEC_UNSHARED`, for as long; and what such
  an object holds itself or owns. A struct with a thread in it (§6) is shared
  from the first thread that is started for it, and where it comes in as a
  parameter that owns.
- **Borrows end with the lock.** Giving a lock back, and waiting on it, may
  change all that the object owns: every borrow into it is `stale-borrow`
  afterwards. So is a pointer that was read from a member that does not own
  (`q->current`), if what it points to is not safe to share. A pointer into the
  object that is stored elsewhere is `escape`.
- **What goes in.** A pointer that is stored in a locked member, or in what one
  owns, is an owner that is given up, a pointer into the same object, or one to
  what is safe to share: else `thread-share`.

- **Wrappers.** A `static` function that is only called may take a lock and leave
  it to its caller, or give back one that its caller took: `static void
  table_lock(void)`, `queue_enter(q)`, `xlock(&q->lock)`. The call takes the lock
  or gives it back. For any other use, the address of a lock that guards
  something is `lock-held`: whoever has it could give the lock back unseen.

### 4. `WEAVEC_LOCKED` and `WEAVEC_UNSHARED`

```c
static struct job *take(struct queue *WEAVEC_LOCKED q);
int queue_init(struct queue *WEAVEC_UNSHARED q, int limit);
```

- **`WEAVEC_LOCKED`** on a parameter: the caller holds the lock of the object.
  In the body it is held at the entry and must be held at each `return`. A call
  without it is `lock-held`.
- **`WEAVEC_UNSHARED`** on a parameter: no other thread has the object while the
  function runs. In the body its locked members are used without the lock. A
  function that makes or destroys the lock of its parameter needs it. A call with
  an object that may be shared is `thread-share`.

Both are part of the function's type, as the other annotations are, and a link
compares them (`definition-mismatch`). `weavec fix` writes the first where every
call that the file has holds the lock, and the second where the function makes or
destroys the lock, or every call has the object for itself.

### 5. Starting a thread

`pthread_create(&t, attributes, function, argument)` in a safe function names a
function, and gives it one of:

- **nothing**: a null pointer or a number;
- **a pointer to what is safe to share**: a global, or an object that lives until
  the thread ends (§6);
- **an owner**, if the function's parameter is `void *WEAVEC_OWNED`: the block
  goes with the thread if the call returns zero, and its type is sendable;
- **a loan**: the address of a local struct or of an element of a local array, or
  a block that the function owns, of a sendable type that is not safe to share.

Anything else is `thread-send`, whose note names the member that cannot go.

What is lent is not used until the thread was joined: `thread-lent`. The loan is
tied to the handle that the call filled (`t`, `threads[i]`): `pthread_join(t, …)`
ends it, a loop that joins each `threads[i]` ends those of `threads`, and where
the call failed there is none. Of an array, the element that a loop lends is
apart from the ones it fills later:

```c
for (int i = 0; i < 4; i++) {
  parts[i] = (struct part){.data = data, .from = i * n / 4, .to = (i + 1) * n / 4};
  if (pthread_create(&threads[i], NULL, sum_part, &parts[i]) != 0) abort();
}
for (int i = 0; i < 4; i++) pthread_join(threads[i], NULL);
for (int i = 0; i < 4; i++) total += parts[i].total;
```

A local whose address the function put in what it lends (`data`) is lent to be
read: a write to it before the join is `thread-lent` too.

`pthread_detach` leaves a thread that nobody joins: what it was lent, or a local
it shares, is `thread-lent`.

The function that a thread runs is a safe function like any other. What it
returns is an owner only as amendment 16 says; otherwise it stores its result in
what it was given.

### 6. How long an object lives

A local that a thread shares is joined before the function returns, on every
path; the error is `thread-lent`, at the `return`, with a note at the start. A
block that a local owns is not released, returned or given away before that.

**A struct that has its threads.** A pool holds its own handles, and its threads
hold the pool:

```c
struct pool {
  pthread_mutex_t lock;
  struct job *WEAVEC_OWNED jobs;
  bool stop;
  pthread_t threads[4];
};
```

A handle in the object that the thread was given ends the search: `pool_new` may
return the pool with its threads running. `pool_free` takes the lock, says
`stop`, gives it back and joins the threads; a struct with a handle in it is
released only after a call that joins one of its handles, on every path
(`thread-lent`).

**When the program runs.** Whether each thread was joined is a matter of counts,
and an object may be released by a function that knows of no thread. So a call
that starts a thread in safe code tells the runtime the object that it gives, and
a release of that object, or the end of a local's scope, while the thread runs is
`release-while-shared`:

```text
weavec: release-while-shared at pool.c:88:3: free of 0x7739bc4a0000: a thread
that was started with it still runs
```

The question costs nothing on the common path: what a thread was given is a block
with a mark (RFC 0058), whose release is not the short one.

### 7. Globals

A global or a `static` local of a safe unit that is not `const`, `_Thread_local`
or shareable is `thread-share` if a function that a thread may run names it, and
nothing below says why that is no race. A thread may run the functions that safe
code starts threads with, what those call, and, if one of them calls through a
pointer, every function of that type whose address is taken. The same goes for
the library's functions that keep state between calls (`unshared` rows: `strtok`,
`localtime`).

Most globals of a program with threads are not shared all the time. The uses of
a global in its file show three patterns:

- **A lock of the file.** A `static` global of a sendable type that some function
  changes while it holds one lock of the file, `static pthread_mutex_t lock`, is
  guarded by that lock: each other use without it is `lock-held`, with a note at
  one that has it. What was read from such a global ends with the lock, as what
  was read from a struct's member does (§3). A pointer that is not an owner
  (`queue_tail`) is guarded too, if a global under the same lock owns something
  of its type (K-A3). The lock that is held at every call of a `static` function
  is held in it: `find(key)` needs no annotation.
- **Set once.** What only the function that `pthread_once(&flag, f)` calls
  changes is read after such a call in the same function.
- **Settled.** What the functions that a thread runs only read, of a frozen type,
  whose address nobody keeps, is changed by the other functions while no thread
  runs. In the function that starts one and has not joined it, a change is
  `thread-share`. Anywhere else the program asks when it runs.

The same goes for `main`, before it starts a thread and after it has joined each:
it uses what a lock guards without the lock, and makes or destroys the lock. So
does a `static` function that only `main` calls, then.

**When the program runs.** The runtime counts the threads that safe code started
and that have not ended. At each change of a settled global, and at each use
without its lock of one that a lock guards, by code that is alone as far as the
compiler sees, the program compares the count with zero, and after a call that
was given the global's address, once more. It stops if a thread runs:

```text
weavec: use-while-shared at main.c:18:5: 'verbose' is changed while another
thread runs
```

That a thread has ended is seen by an acquiring load of the count, so that what
the thread wrote is there. A read that a thread makes costs nothing.

**Across files.** A unit sees its own calls. The record that each safe unit leaves
(RFC 0051 §5) lists for each function what it calls and which such globals it
names, and the link and `weavec check` follow them from the threads' functions.
A global that other files can name is settled if each of them only changes it by
its name, which the unit that does it makes its program ask about: a unit that
keeps its address, or that changes one it does not know to be shared (no header
declares it), is named in the error.

### 8. The report and the fixes

`release-while-shared` and `use-while-shared` are the new reports. The rules are RFC 0046's:
`lock-held`, `thread-share`, `thread-send` and `thread-lent`, whose pages get a
part for C.

### 9. The ledger

A function that starts a thread is listed as in C++, with what it gives, and the
audit no longer counts a thread as a reason to be `WEAVEC_GUARDED`.

## Alternatives

- **Naming the lock** (`guarded_by(lock)`, as Clang's analysis has it). It allows
  two locks in a struct. It also allows a member that says nothing, which is the
  bug to catch, and the agent that forgot the lock writes the attribute. RFC 0046
  decided this for C++ (D3). For a global of the file nothing has to be said: the
  uses say it, and the one that differs is the error.
- **Rejecting every global that is not a struct with its lock**, as the first
  version of this RFC did. A lock beside its data at file scope, and options
  that `main` sets before it starts a thread, are how C is written: a rewrite
  that starts with moving each of those into a struct is not one that a team
  begins.
- **Reading the argument's type at the thread's function**, from its first
  conversion, rather than asking the runtime. The conversion is checked already.
- **Asking for a join when the program compiles, always.** Pools and servers join
  in another function, after a flag, by a count. A rule that sees one function
  either rejects them or believes them.
- **No statement about C**, as before. It is what makes "rewrite it in safe C"
  impossible for a program with threads.

## Unresolved questions

None.

## Future work

- A counted share (RFC 0064) for a thread, by the `void *` that starts it.

## Implementation amendments

1. **`type` rows (§1).** What the C library names by a typedef has a row of its
   own kind, `type pthread_mutex_t : lock;`, since `class` rows are by the names
   of C++'s classes. `FILE` is shareable: the library locks it. A `pthread_t` is
   a pointer on some platforms, and is a handle all the same: the address of a
   member that is one is no address of a pointer field.
2. **Members that settle (§3).** A locked member that no function of the file
   changes while other threads have the object (`q->capacity`, which only the
   function that made the queue sets) is read without the lock. The struct must
   be one of the unit's own source file, so that all its uses are seen.
3. **Members of the owner alone (§6).** Of a struct that has its threads, a
   member that no function that a thread runs names (`pool->started`) is used by
   the function that owns the struct without the lock.
4. **A whole struct (§3)** that has a lock is not copied or assigned without the
   lock being held.
5. **A lock that is held to read (§3).** A call that is given the object while its
   lock is held `shared` is `lock-held` if the function may change what the lock
   guards: its parameter is not `const` and its body writes, or is not seen.
6. **Calls through pointers (§7)** reach the functions of the same type.
7. **Structs of the system's headers** are opaque to `thread-send`: what is in a
   `struct addrinfo` is the library's affair.
8. **Structs with atomics.** A struct with an atomic member and no lock (`struct
   ticker { atomic_bool stop; …; unsigned every; }`) is shared all the same if
   what is not atomic in it settles.
9. **What a lent struct points to (§5).** A local whose address is only in the
   struct that is lent is lent with it, and is the function's again after the
   join.
10. **What a thread only reads (§5).** A local that is lent to a thread whose
    function only reads it may be lent to the next one too, and be read
    meanwhile. A change before the join is `thread-lent`.
11. **`thrd_create`** runs over `pthread_create` in a guarded program, with the
    same questions.
12. **Records (§7)**: `S`, a function that safe code starts a thread with; `R`, a
    function that other files can call, with what it calls; `H`, a use of a
    global that is not safe to share; `V`, a global that a file may change
    unseen.
13. **What a pointer passed to a function does (§7).** A function that is given
    the address of a settled global may change it. The program asks after the
    call, not while it runs: a function that starts and joins a thread and writes
    through such a parameter meanwhile is not found.
14. **What the lent struct points to (§5, in place of amendment 9).** Each
    pointer that the function put in the struct, at any distance, leads to memory
    that is lent with it: to be read, if the member is a pointer to `const`, and
    otherwise the thread's alone. The memory may be a local, a static local of a
    function that no thread runs, a block that a local owns or points to, or what
    a parameter leads to. It may not be reached through a struct that has a lock,
    whose lock says nothing to the thread. That is what `chunks_mut` is for in
    Rust:

    ```c
    struct part { int *WEAVEC_COUNTED_BY(n) data; size_t n; };
    struct part left = {data, n / 2}, right = {data + n / 2, n - n / 2};
    pthread_create(&thread, NULL, sort, &left);
    sort(&right);
    pthread_join(thread, NULL);
    ```

    - *By any name.* Until the join, `thread-lent` finds a use of the memory
      through each local that may lead to it: another pointer, a copy of the
      struct, a pointer to a pointer. Where a pointer may lead is read from every
      assignment in the function; one that was given another value before the
      thread was started, or since, leads there no longer.
    - *Parts.* If a member says how much it reaches (`WEAVEC_COUNTED_BY`,
      `WEAVEC_SIZED_BY`, `WEAVEC_ENDED_BY`, or it points to one object and nothing
      in the file indexes it), several threads may be lent parts of one array, and
      the function may pass a part of its own to another in such a struct. The
      parts are compared when the program runs, where the thread starts or the
      function is called, with those of each thread that was not joined yet:
      `overlap-while-shared` if one of the two may change what both reach. The
      parts of a thread that this one is a part of the work of are not compared:
      a thread divides what it was lent among threads of its own. Bounds checks
      keep each thread within its part.
    - *Otherwise* a second thread that may use the same memory is `thread-lent`
      when it compiles, and the note says to declare the bound; `weavec fix` writes
      it where the uses show it.
    - K-A2 holds for what a parameter leads to as well: that two parameters of
      the function lead to the same memory is not known.
    - The runtime keeps 16 parts for each of 4096 threads that wait to be joined
      (`__weavec_rt_parts`, `__weavec_rt_joined`); a program with more is not
      compared beyond that, and may have a data race on scalars, never a use of
      memory that is gone.
15. **Counts for the fixer (RFC 0049, E1).** `n * sizeof *p` in a library call is
    evidence of the count `n`, and so is a call of a function of the file whose
    parameter needs a count by its own uses, though it does not declare it.
16. **Results of threads (§5).** A thread's function may return a block: its
    result is `void *WEAVEC_OWNED`, and the function that starts the thread takes
    the block where it joins it, `pthread_join(thread, &result)`, by the same
    handle (`joins(a0, a1)` in the table says where the result goes). `result` is
    an owner from then on, as the pointer that `asprintf` fills is. A join that
    gives no place for the block, or a function that never joins the thread, is
    `thread-send`. This replaces the last sentence of §5.
17. **Numbers (§5).** `(void *)(intptr_t)index` may be given to a thread whose
    function, in the same file, only reads its parameter as a number, and a
    `static` function that only threads run may return one, if each function that
    starts it joins it by a local handle and reads the result as a number.
    Elsewhere an integer is no pointer, as before.
18. **`pthread_exit(value)` (§5).** It returns `value` from the thread
    (`quits(a0)` in the table), so it follows the rules of `return`: a block is
    given only by a function whose result is `WEAVEC_OWNED`, the function's
    locals own nothing then, no lock is held, and nothing is lent. That holds
    in `main` too, whose locals end with it. A `value` that is not null is for a
    `static void *f(void *)` that only threads run: another function's caller
    would not know what its thread returns (`thread-send`). Threads whose
    handles are elements of one array are told apart by constant indexes.
    Test `test/Safe/threads-exit.c`.
19. **Linked queues behind a lock (§3, §6).** A queue whose jobs are linked both
    ways, or that keeps the address of its last link, was an error in four places.

    - `job->prev = q->tail` stores a pointer into what the lock guards in a job
      that this thread still owns alone. It is accepted if the job goes into what
      the same lock guards before the lock is given back: stored in an owner
      there, or given as `WEAVEC_OWNED` beside something of that lock. If it does
      not, or it is released or assigned first, the store is `escape`, reported
      where it is (`State::within`).
    - The pointer to an owner that the lock guards (`struct job *WEAVEC_OWNED
      *tail`) is a pointer into the same object as `prev` is (K-A3).
    - A job that was taken out through its own links (RFC 0043, amendments 70 and
      152) belongs to the function, and may be used after the lock is given back.
      What its `prev` still points to is another matter: reading that is a data
      race, which K-A3 leaves open.
    - An address that an object keeps of itself (`q->tail = &q->head`, in a
      function that makes the queue) is not known to another thread, so the
      object stays `WEAVEC_UNSHARED`. A call of a function of the file whose
      `WEAVEC_ESCAPES` parameter is kept in no other way does not end that for
      the caller either (`ThreadFacts::keeps`).

    Tests `test/Safe/threads-linked-queue.c`, `test/Convert/thread-queue.c`.

A server with a pool of threads, written in Safe C as a trial, found the
following: two holes, then code that is correct and was rejected.

20. **What is read with a member (§3).** `p->busy[i]` reads the count that
    bounds `busy`, and `v->as.number` reads the tag of `as`: the program
    compares them where the code does not name them. Such a member is used there
    too (`readWith`), so if it changes under the lock, the lock is held. It was
    not asked for before: a pointer that nothing changes, beside a count that
    another thread changes, was read without the lock, and a stale count could
    let an access out of its block. Test `test/Safe/threads-read-with.c`.
21. **What is declared `const` (§2).** `const` members need no lock, and
    `*(char **)&job->name = …` changed one. A cast that removes `const` from the
    address of a member, or of a local, that is *declared* `const` is
    `pointer-cast`. A global is in memory that cannot be written, and a pointer
    to `const` may lead to an object that is not: both stay as they were, the
    second by K-A2. Test `test/Safe/const-objects.c`.
22. **Members that settle (§3).** A member that owns a block needs no lock
    either, if nothing in the file changes it *or what is in the block* while
    other threads may have the object. A use that could change the block counts
    as a change of the member: a store through it, an argument to a parameter
    that is not a pointer to `const`, a copy into a pointer that is not. A struct
    with no lock of its own is shared (amendment 8) also if it is one of its
    members that has a lock, as `struct server { int port; struct queue queue;
    }` has. An object of such a struct is written as a whole only while no other
    thread has it, and is not copied as a whole if a lock guards a part of it.
    A compound literal is the function's own: `*q = (struct queue){0}` needs only
    `q` to be unshared. Tests `test/Safe/threads-settled-owners.c`,
    `threads-loose-structs.c`.
23. **Structs in a header (§3, §7).** Amendments 8 and 22 were for structs of
    the file only, since another file could change the member. Now a file assumes
    that none does and records what it assumed; the link and `weavec check`
    compare the files, as they do for globals (amendment 12). Records: `M`, a
    member of a struct in a header that is read without the struct's lock; `W`, a
    member that is changed where other threads may have the object; `L`, a struct
    with no lock whose objects the file's threads share. `M` and `W` of one
    member are `lock-held`, `L` and `W` of one struct `thread-share`. A file that
    starts no thread records `W` too, for a struct with a lock, or with a member
    that is atomic or has one: no error is its own. Test
    `test/Driver/threads-members.c`.
24. **An element by a local (§5).** `struct task *t = &tasks[i];`, where `t`,
    `tasks` and `i` do not change as long as there is a `t`, is the element:
    where the thread is started, where it is joined (`t->thread`) and between.
    Test `test/Safe/threads-elements.c`.
25. **Helpers that are given a node (§3, §6).** `static void unlink(struct table
    *WEAVEC_LOCKED t, struct entry *WEAVEC_ESCAPES e)`: if one parameter is
    `WEAVEC_LOCKED` and its struct owns objects of the type that a
    `WEAVEC_ESCAPES` parameter points to, that one is taken to be in what the
    lock guards. The body may then link it, and what it links to, into the
    table. Each caller gives one that it found there while it holds the lock, or
    one that it has for itself; another is `thread-share`. The fix for the errors
    of a body without the annotation writes it. Test
    `test/Safe/threads-locked-helpers.c`, `test/Convert/thread-lru.c`.
26. **The flag that a handler sets (§4).** A global `volatile sig_atomic_t` is
    what C lets a signal handler set, and what `signal-handler` says to use. It
    was a global with no lock, changed while a thread runs: `use-while-shared`
    when the signal came. It is shareable, in Safe C++ too: it is read and
    written as one. Tests `test/Guards/signal-flag-threads.c`,
    `test/Safe/cxx-signal-flag.cpp`.
27. **A block from the program's own allocator (§3).** An object that a function
    gives its caller may have threads already, so its members were used under
    its lock only. A `void *WEAVEC_OWNED` result has no type yet: what `xcalloc`
    returns is a block that no thread has, as `calloc`'s is. Test
    `test/Safe/threads-own-allocator.c`.
28. **What a pool keeps is lent to it, and a lock that is given back for a while
    (§2, §3).** (2026-12-27) A job server written in Safe C showed these. *What
    a call keeps:* `pool_new(&names)` starts threads that read `names` through a
    pointer to `const`, and nothing said so to its caller, which could change
    `names.count` or free `names.text` while they ran. What a call keeps by a
    `WEAVEC_ESCAPES` parameter, in the object that it returns or in a shared one
    that it is given, is now lent until that object is released: a change of it
    is `thread-lent`. This takes a function that takes the object as
    `WEAVEC_OWNED` to end its threads, as K6 does. When it is released, a local
    with a lock is the function's alone again, and is read without the lock.
    *What the local owns* is lent with it: `free(names.text)` between a start
    and its join was accepted. *Structs without a lock of their own:* a struct
    whose lock is in a member struct, or that has an atomic member beside plain
    ones, was not checked in a function that takes no lock. *A struct that a
    file only names* (`struct queue;`) could not be shared at all. It is taken
    to be safe to share, which the unit records (`A`), and a file that defines
    it and finds that it is not safe records that (`B`); `weavec check` and the
    link compare them, and report `thread-share`. *A function that a caller runs
    with the lock held* (`WEAVEC_LOCKED`, or a `static` one whose callers hold
    it) may give the lock back and take it again, or wait: it has to hold it
    where it returns. Another thread may release what the lock guards meanwhile,
    so the caller's borrows of that end at the call (`stale-borrow`); for a
    `static` helper they did not. Such a function is not `WEAVEC_PRESERVES`. *A
    global that only an external function uses,* which no thread of the file
    runs, is not compared when the program runs: whether another file's thread
    calls the function is the link's question, which it already asked. Tests
    `test/Safe/threads-kept-config.c`, `threads-nested-lock.c`,
    `threads-relocks.c`, `test/Driver/threads-opaque.c`,
    `test/Guards/main-only-global.c`.
29. **Several views of one object, and views of `const`.** (2026-12-27) A search
    program in Safe C gave each of its threads a struct with pointers to the
    same queue, the same matcher and the same options. An object whose address
    two locals had was shared for good, so that reading the queue after the join
    was `thread-lent`. Each object now knows all the locals that have its
    address, and is the function's again when none of them is lent. Lending a
    struct that has only pointers to `const` to what it is given leaves these
    objects readable while the thread runs; and a function that is given a
    struct whose pointers all say `WEAVEC_BORROWED` keeps none of them. Test
    `test/Safe/threads-several-views.c`.
30. **Blocks that go to a pool of another file.** (2026-12-28) A thread pool
    takes its jobs as `void *WEAVEC_OWNED`, so that a job's type was not asked
    where it was given, and a pointer in the job was a race that nothing
    reported. Each file now records where a block of a type that is not safe to
    send becomes a `void *` (in an argument, a member or a global), what is
    stored where, and from what a thread takes one. `weavec check` and the link
    follow these from file to file, and a block that a thread may take is
    `thread-send`, with the member that is the cause, where the block was given,
    and where the thread takes it. A pool that no thread takes from, such as a
    list of any values, is not concerned. Test `test/Driver/threads-erased.c`.
31. **Graphs that threads read.** (2026-12-28) A pointer to `const` could go to
    a thread only if everything below it was `const` or owned; most programs
    have a plain pointer there (`last`, `parent`, an index into a list), and a
    linker that only read its symbols in several threads was rejected. Where it
    was accepted, for a local that is lent, nothing said that a thread does not
    change what lies behind such a pointer: `*part->options->count += 1` in two
    threads was a race with no error. A thread may now be given a pointer to
    `const` to any struct whose members have types that the files know. What a
    plain pointer below it leads to is *read*: the file records the types of
    these objects, and the members that lead to numbers or to a `void *`. It
    also records what each function changes: the types of the objects that it
    stores to, or takes a writable address in, and the members of the second
    kind that it uses as more than a pointer to `const`. `weavec check` and the
    link compare the two for every function that a thread runs, and a change is
    `thread-share`, with the place of the change and the place where the threads
    were given the object. A struct that a file only names is looked up where
    another file defines it. An object under its lock, an atomic, and what a
    function changes in its own locals are not concerned. That the thread which
    started the others changes nothing below the pointer meanwhile is checked
    for the function that starts them; K-A2 is about the rest. In C only. Test
    `test/Driver/threads-read.c`.
32. **An argument under the name of its struct** (§3). `struct pool *pool =
    arg;` is how each start function begins. A block taken out of `pool` under
    its lock, worked on with the lock given back, and stored again was "still
    owned" by a place of `arg`, for which nothing had said that the lock was the
    one of `pool`. The unlock now ends, and the lock gives, the places of what
    `arg` points to as well. Test: `test/Safe/threads-relocked-argument.c`.
33. **Paths that a flag tells apart** (§5). A thread whose start may fail is
    joined under a flag: `int started = pthread_create(…) == 0; … if (started)
    pthread_join(…);`, or `started = true;` where the call gave 0. The paths met
    after the first test, and the struct was lent on both. A local holds the
    call's answer, or whether it was 0, and the paths that the flags and the
    repeated tests of a function tell apart are followed one by one, as
    ownership does (RFC 0043 amendment 123): at most 24 for a block, and joined
    as before where there are more. The same goes for a lock that is given back
    and taken again under one test. Test: `test/Safe/threads-by-flags.c`.
34. **Globals of the C library that the program declares (§7).** `extern char
    **environ;`, which `environ(7)` asks for, was the program's own global,
    which a thread may not read. A variable with C linkage that the table knows
    and that the file does not define is the library's. Test
    `threads-library-globals.c`.

## Measured gates

Measured on x86-64 Linux (LLVM 23.1.0) on 2026-12-26. The programs are plain C
with `pthread_*`, as they are found: `test/Convert/thread-*.c` without its
comments. *Errors* are those of `-fweavec-safe` on the plain program, *changed*
the lines that `weavec fix` alone wrote or changed (two of them for a file with
nothing to say: the header, and the pragma that makes the file safe). Afterwards
each program has no error and prints what it printed before, at `-O0`, `-O2` and
under `-fweavec-safe-checks=full`.

| Program                                 | Lines | Errors | Changed |
| --------------------------------------- | ----: | -----: | ------: |
| cache (a table behind one lock)         |    90 |     10 |       6 |
| config (set once, then read)            |    53 |      5 |       4 |
| forks (an array of locks)               |    33 |      0 |       2 |
| future (a value handed over)            |    64 |      6 |       9 |
| globals (a counter and a list)          |    66 |      6 |       6 |
| logger (a file behind a lock)           |    41 |      0 |       2 |
| once (`pthread_once`)                   |    16 |      0 |       2 |
| parts (one array, a part each)          |    40 |      1 |       3 |
| philosophers                            |    33 |      0 |       2 |
| pool (a queue of jobs)                  |   116 |     12 |       7 |
| pool-stop (one that stops and is freed) |    93 |     28 |       9 |
| results (blocks and numbers returned)   |    68 |      2 |       5 |
| ring (a bounded queue)                  |    34 |      0 |       2 |
| rwmap (readers and a writer)            |    48 |     24 |       8 |
| server (a thread for each connection)   |    34 |      4 |       5 |
| sort (merge sort that forks)            |    57 |      1 |       4 |
| stripes (a lock for each bucket)        |    74 |     10 |       6 |
| sums (a slice for each thread)          |    44 |      1 |       3 |
| ticker (a thread told to stop)          |    33 |      2 |       4 |

The same programs in Rust need `Arc<Mutex<…>>`, `thread::scope` or a channel
where C keeps the struct with its lock, and `split_at_mut` or `chunks_mut` for
the three that divide an array.
