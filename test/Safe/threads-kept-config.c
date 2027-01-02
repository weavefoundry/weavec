// RFC 0067 amendment 28: what a call keeps in the pool that it returns, or in a
// shared object that it is given, is lent for as long as that lives: its threads
// read it through a pointer to `const`.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct names {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED text;
  int count;
};
struct pool {
  pthread_mutex_t lock;
  const struct names *names;
  pthread_t thread;
};
struct pool *WEAVEC_OWNED pool_new(const struct names *WEAVEC_ESCAPES names);
void pool_use(struct pool *p, const struct names *WEAVEC_ESCAPES names);
void pool_run(struct pool *p);
void pool_free(struct pool *WEAVEC_OWNED p);

int changedWhilePoolLives(void) {
  struct names names = {0};
  names.count = 1;
  struct pool *p = pool_new(&names);
  if (!p) {
    names.count = 2;
    return 1;
  }
  int seen = names.count;
  names.count = 3; // expected-error {{'names' is changed while a thread may still read it [weavec-safe:thread-lent]}}
  pool_run(p);
  free(names.text); // expected-error {{'names' is changed while a thread may still read it [weavec-safe:thread-lent]}}
  names.text = NULL; // expected-error {{'names' is changed while a thread may still read it [weavec-safe:thread-lent]}}
  pool_free(p);
  names.count = 4;
  return seen;
}

int givenLater(struct pool *p) {
  static const struct names none = {0};
  struct names names = {0};
  names.text = strdup("a");
  pool_use(p, &names);
  names.count++; // expected-error {{'names' is changed while a thread may still read it [weavec-safe:thread-lent]}}
  pool_use(p, &none);
  free(names.text); // expected-error {{'names' is changed while a thread may still read it [weavec-safe:thread-lent]}}
  return 0;
}

// Another pool, after the first.
int twoPools(void) {
  struct names names = {0};
  for (int i = 0; i < 2; i++) {
    names.count = i;
    struct pool *p = pool_new(&names);
    if (p)
      pool_free(p);
  }
  return names.count;
}

// An object that no thread has: nothing changes it at the same time.
struct parser {
  const struct names *names;
  int at;
};
struct parser *WEAVEC_OWNED parser_new(const struct names *WEAVEC_ESCAPES n);
void parser_free(struct parser *WEAVEC_OWNED p);
int oneThread(void) {
  struct names names = {0};
  struct parser *p = parser_new(&names);
  names.count = 3;
  parser_free(p);
  return names.count;
}

// The lock of a local is the function's again when the pool that had it is gone.
struct log {
  pthread_mutex_t lock;
  int lines;
};
struct workers;
struct workers *WEAVEC_OWNED workers_new(struct log *WEAVEC_ESCAPES log);
void workers_free(struct workers *WEAVEC_OWNED w);
int lockOfALocal(void) {
  struct log log = {.lines = 0};
  pthread_mutex_init(&log.lock, NULL);
  struct workers *w = workers_new(&log);
  if (w)
    workers_free(w);
  int lines = log.lines;
  pthread_mutex_destroy(&log.lock);
  return lines;
}
int whileTheyRun(void) {
  struct log log = {.lines = 0};
  pthread_mutex_init(&log.lock, NULL);
  struct workers *w = workers_new(&log);
  int lines = log.lines++; // expected-error {{'log.lines' is used and 'log.lock' is not held here [weavec-safe:lock-held]}}
  workers_free(w);
  pthread_mutex_destroy(&log.lock);
  return lines;
}
int twoHaveIt(void) {
  struct log log = {.lines = 0};
  pthread_mutex_init(&log.lock, NULL);
  struct workers *a = workers_new(&log);
  struct workers *b = workers_new(&log);
  if (a)
    workers_free(a);
  int lines = log.lines++; // expected-error {{'log.lines' is used and 'log.lock' is not held here [weavec-safe:lock-held]}}
  if (b)
    workers_free(b);
  lines += log.lines;
  pthread_mutex_destroy(&log.lock);
  return lines;
}

// The same for a thread that the function starts itself: what the struct owns
// is what the thread reads.
static void *shows(void *arg) {
  const struct names *n = arg;
  if (n->text)
    puts(n->text);
  return NULL;
}
void eats(char *WEAVEC_OWNED s);
int freedWhileRead(void) {
  struct names names = {strdup("x"), 0};
  pthread_t t;
  if (pthread_create(&t, NULL, shows, &names) != 0) {
    free(names.text);
    return 1;
  }
  int length = names.text ? (int)strlen(names.text) : 0;
  free(names.text); // expected-error {{'names' is changed while a thread may still read it [weavec-safe:thread-lent]}}
  pthread_join(t, NULL);
  return length;
}
int takenWhileRead(void) {
  struct names names = {strdup("x"), 0};
  pthread_t t;
  if (pthread_create(&t, NULL, shows, &names) != 0) {
    free(names.text);
    return 1;
  }
  eats(names.text); // expected-error {{'names' is changed while a thread may still read it [weavec-safe:thread-lent]}}
  pthread_join(t, NULL);
  return 0;
}
