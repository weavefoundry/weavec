// What a file's own uses of a global show (RFC 0067 §7): that it is changed
// only while no thread runs, that one lock is held at each use, or that
// 'pthread_once' sets it first.
//
// RUN: %weavec_cc -std=gnu23 -fweavec-safe -fsyntax-only -Xclang -verify %s

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_rwlock_t gate = PTHREAD_RWLOCK_INITIALIZER;

// Settled: 'main' sets them, threads read them.
static bool verbose;
static const char *title = "none";
static int limits[4];
static bool late;
static int resumed;

// Locked: 'lock' is held at each use but those of 'main' alone.
static long total;
static long forgotten;
struct entry {
  struct entry *WEAVEC_OWNED next;
  int key;
  int value;
};
static struct entry *WEAVEC_OWNED table[16];
static struct entry *newest; // (What 'table' owns, under the same lock.)
static long looked;

// Set by the first call of 'pthread_once'.
static pthread_once_t once = PTHREAD_ONCE_INIT;
static unsigned squares[16];
static unsigned cubes[16];

static void fill(void) {
  for (unsigned i = 0; i < 16; i++) {
    squares[i] = i * i;
    cubes[i] = i * i * i; // expected-note {{set here, by what 'pthread_once' calls: call 'pthread_once(&once, …)' before this}}
  }
}

static unsigned square(unsigned of) {
  pthread_once(&once, fill);
  return squares[of % 16];
}

static unsigned cube(unsigned of) {
  return cubes[of % 16]; // expected-error {{'cubes' may not be set yet, or by another thread just now [weavec-safe:thread-share]}} expected-note {{explains this rule}}
}

// Each call is made with the lock held.
static struct entry *find(int key) {
  for (struct entry *e = table[key & 15]; e != NULL; e = e->next)
    if (e->key == key)
      return e;
  return NULL;
}

static void put(int key, int value) {
  pthread_mutex_lock(&lock);
  struct entry *e = find(key);
  if (e == NULL) {
    struct entry *made = calloc(1, sizeof *made);
    if (made == NULL)
      abort();
    made->key = key;
    made->next = table[key & 15];
    table[key & 15] = made;
    newest = made;
    e = made;
  }
  e->value = value;
  pthread_mutex_unlock(&lock);
}

static int get(int key) {
  pthread_mutex_lock(&lock);
  struct entry *e = find(key);
  const int value = e == NULL ? -1 : e->value;
  pthread_mutex_unlock(&lock);
  return value;
}

static int getLate(int key) {
  pthread_mutex_lock(&lock);
  struct entry *e = find(key);
  pthread_mutex_unlock(&lock); // expected-note {{given back here: use it before this, copy what is needed, or take the object out and own it}}
  return e == NULL ? -1 : e->value; // expected-error {{'e' points into what a lock guards, which was given back [weavec-safe:stale-borrow]}}
}

static int last(void) {
  pthread_mutex_lock(&lock);
  const int key = newest == NULL ? -1 : newest->key;
  pthread_mutex_unlock(&lock);
  return key;
}

static void empty(void) {
  pthread_mutex_lock(&lock);
  newest = NULL;
  for (int i = 0; i < 16; i++)
    while (table[i] != NULL) {
      struct entry *next = table[i]->next;
      table[i]->next = NULL;
      free(table[i]);
      table[i] = next;
    }
  pthread_mutex_unlock(&lock);
}

static int entries(void) {
  int count = 0;
  for (int i = 0; i < 16; i++)
    for (struct entry *e = table[i]; e != NULL; e = e->next)
      ++count;
  return count;
}

static void add(long by) {
  pthread_mutex_lock(&lock);
  total += by;
  forgotten += by; // expected-note {{it is held where 'forgotten' is used here: take it before this and give it back after the last use}}
  pthread_mutex_unlock(&lock);
}

static long read(void) {
  return forgotten; // expected-error {{'forgotten' is used and 'lock' is not held here [weavec-safe:lock-held]}}
}

static long look(void) {
  pthread_rwlock_rdlock(&gate); // expected-note {{other threads read it at the same time; take the lock to write here}}
  const long now = looked;
  looked = now + 1; // expected-error {{'looked' is changed while 'gate' is held to read [weavec-safe:lock-held]}}
  pthread_rwlock_unlock(&gate);
  return now;
}

static void reset(void) {
  pthread_rwlock_wrlock(&gate);
  looked = 0;
  pthread_rwlock_unlock(&gate);
}

static void *worker(void *given) {
  (void)given;
  for (int i = 0; i < limits[1]; i++) {
    add(i);
    put(i, i);
  }
  if (verbose)
    printf("%s\n", title);
  reset();
  return late || resumed ? NULL
                         : (printf("%ld %u %u %d %d %ld\n", read(), square(3),
                                   cube(3), get(1), getLate(2), look()),
                            NULL);
}

int main(int argc, char **argv) {
  if (argc > 1 && strcmp(argv[1], "-v") == 0)
    verbose = true;
  title = "run";
  for (int i = 0; i < 4; i++)
    limits[i] = 100 * i;
  total = 1;
  pthread_t thread;
  if (pthread_create(&thread, NULL, worker, NULL) != 0) // expected-note {{started here: change it before this, or after the thread was joined; or hold a lock of the file at each use of it}}
    return 1;
  late = true; // expected-error {{'late' is changed while a thread may still read it [weavec-safe:thread-share]}}
  pthread_join(thread, NULL);
  resumed = 1;
  printf("%ld %d %d\n", total, entries(), last());
  empty();
  return 0;
}
