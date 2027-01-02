// RFC 0067 amendment 29: an object whose address is in several locals of the
// function is its own again when no thread has any of them; and a function that
// is given a struct with a pointer to 'const' only reads what that leads to.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <pthread.h>
#include <stddef.h>
#include <weavec.h>
struct queue {
  pthread_mutex_t lock;
  int length;
};
struct worker {
  struct queue *WEAVEC_BORROWED queue;
};
struct view {
  struct queue *WEAVEC_BORROWED queue;
};
struct keeper {
  struct queue *queue;
};
void fill(struct view *v);
void keep(struct keeper *WEAVEC_ESCAPES k);
static void *work(void *argument) {
  const struct worker *w = argument;
  pthread_mutex_lock(&w->queue->lock);
  w->queue->length++;
  pthread_mutex_unlock(&w->queue->lock);
  return NULL;
}
int joined(void) {
  struct queue queue = {PTHREAD_MUTEX_INITIALIZER, 0};
  struct worker worker = {&queue};
  pthread_t thread;
  if (pthread_create(&thread, NULL, work, &worker) != 0)
    return 1;
  struct view view = {&queue};
  fill(&view);
  pthread_join(thread, NULL);
  return queue.length;
}
int running(void) {
  struct queue queue = {PTHREAD_MUTEX_INITIALIZER, 0};
  struct worker worker = {&queue};
  pthread_t thread;
  if (pthread_create(&thread, NULL, work, &worker) != 0)
    return 1;
  struct view view = {&queue};
  fill(&view);
  int now = queue.length; // expected-error {{'queue.length' is used and 'queue.lock' is not held here [weavec-safe:lock-held]}}
  pthread_join(thread, NULL);
  return now;
}
// (The second thread has it still.)
int one_of_two(void) {
  struct queue queue = {PTHREAD_MUTEX_INITIALIZER, 0};
  struct worker first = {&queue};
  struct worker second = {&queue};
  pthread_t a;
  pthread_t b;
  if (pthread_create(&a, NULL, work, &first) != 0)
    return 1;
  if (pthread_create(&b, NULL, work, &second) != 0) {
    pthread_join(a, NULL);
    return 1;
  }
  pthread_join(a, NULL);
  int now = queue.length; // expected-error {{'queue.length' is used and 'queue.lock' is not held here [weavec-safe:lock-held]}}
  pthread_join(b, NULL);
  return now + queue.length;
}

struct options {
  int depth;
};
struct walk {
  const struct options *WEAVEC_BORROWED options;
  int n;
};
struct change {
  struct options *WEAVEC_BORROWED options;
  int n;
};
struct reader {
  const struct options *WEAVEC_BORROWED options;
};
void walk_path(struct walk *w);
void change_path(struct change *w);
int search(const struct options *o);
static void *read_all(void *argument) {
  const struct reader *w = argument;
  search(w->options);
  return NULL;
}
int both_read(const struct options *options) {
  struct reader worker = {options};
  pthread_t thread;
  if (pthread_create(&thread, NULL, read_all, &worker) != 0)
    return 1;
  struct walk walk = {options, 0};
  walk_path(&walk);
  pthread_join(thread, NULL);
  return 0;
}
int one_changes(struct options *options) {
  struct reader worker = {options};
  pthread_t thread;
  if (pthread_create(&thread, NULL, read_all, &worker) != 0)
    return 1;
  struct change change = {options, 0};
  change_path(&change); // expected-error {{'options' is changed by way of 'change' while a thread may still read it [weavec-safe:thread-lent]}}
  pthread_join(thread, NULL);
  return 0;
}
