// RUN: %weavec_cc -std=gnu23 -fweavec-safe -Xclang -verify -c %s -o %t.o
// RFC 0067 §5: what the struct that a thread is given points to is lent too:
// all of it, or the part that its members say, which the program compares.
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct part {
  int *WEAVEC_BORROWED WEAVEC_COUNTED_BY(n) data;
  size_t n;
};
struct view {
  const int *WEAVEC_BORROWED WEAVEC_COUNTED_BY(n) data;
  size_t n;
};
// (Nothing says how much of it.)
struct whole {
  int *WEAVEC_BORROWED data; // expected-note {{fix (likely): declare it 'int *WEAVEC_COUNTED_BY(2) WEAVEC_BORROWED data'; '2' bounds its index}}
};
static void *add(void *given) {
  struct part *part = given;
  for (size_t i = 0; i < part->n; i++)
    part->data[i]++;
  return NULL;
}
static void *look(void *given) {
  struct view *view = given;
  for (size_t i = 0; i < view->n; i++)
    if (view->data[i] < 0)
      abort();
  return NULL;
}
static void *addTwo(void *given) {
  struct whole *whole = given;
  for (int i = 0; i < 2; i++)
    whole->data[i]++;
  return NULL;
}

// This thread and another, each with a half.
void halves(int *WEAVEC_COUNTED_BY(n) data, size_t n) {
  struct part left = {data, n / 2};
  struct part right = {data + n / 2, n - n / 2};
  pthread_t thread;
  if (pthread_create(&thread, NULL, add, &left) != 0) {
    add(&left);
    add(&right);
    return;
  }
  add(&right);
  pthread_join(thread, NULL);
  data[0]--;
}

// Several, each with an element of an array.
int parts(void) {
  int *all = calloc(100, sizeof *all);
  if (all == NULL)
    return 1;
  struct part each[4];
  pthread_t threads[4];
  int started = 0;
  for (int i = 0; i < 4; i++) {
    each[i] = (struct part){all + (size_t)i * 25, 25};
    if (pthread_create(&threads[i], NULL, add, &each[i]) != 0)
      break;
    started++;
  }
  int sum = 0;
  for (int i = 0; i < started; i++) {
    pthread_join(threads[i], NULL);
    sum += each[i].data[0];
  }
  sum += all[99];
  free(all);
  return sum;
}

// A block of its own for each thread, which its struct owns.
struct block {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) data;
  size_t n;
};
static void *addBlock(void *given) {
  struct block *block = given;
  for (size_t i = 0; i < block->n; i++)
    block->data[i]++;
  return NULL;
}
int blocks(void) {
  struct block each[2];
  pthread_t threads[2];
  int sum = 0;
  int started = 0;
  for (int i = 0; i < 2; i++) {
    int *own = calloc(4, sizeof *own);
    if (own == NULL)
      break;
    each[i] = (struct block){own, 4};
    if (pthread_create(&threads[i], NULL, addBlock, &each[i]) != 0) {
      free(each[i].data);
      each[i].data = NULL;
      break;
    }
    started++;
  }
  for (int i = 0; i < started; i++) {
    pthread_join(threads[i], NULL);
    sum += each[i].data[0];
    free(each[i].data);
  }
  return sum;
}

// Reading on is fine while the thread only reads.
int readers(void) {
  int data[4] = {1, 2, 3, 4};
  struct view view = {data, 4};
  pthread_t thread;
  if (pthread_create(&thread, NULL, look, &view) != 0)
    return 1;
  const int *same = data;
  const int sum = data[0] + same[1];
  pthread_join(thread, NULL);
  data[0] = sum;
  return data[0];
}

// `at` is another array's by then.
void elsewhere(void) {
  int data[4] = {0};
  int other[4] = {0};
  int *at = data;
  at[0] = 1;
  at = other;
  struct part part = {data, 4};
  pthread_t thread;
  if (pthread_create(&thread, NULL, add, &part) != 0)
    return;
  at[1] = 1;
  pthread_join(thread, NULL);
  at = data;
  at[1] = 1;
}

void direct(void) {
  int data[4] = {0};
  struct part part = {data, 2};
  pthread_t thread;
  if (pthread_create(&thread, NULL, add, &part) != 0) // expected-note {{the thread that was started here is given a part of it: join the thread before this, or pass this one's part to a function in such a struct too}}
    return;
  data[3] = 1; // expected-error {{'data' is used while a thread may still change it [weavec-safe:thread-lent]}}
  pthread_join(thread, NULL);
}

void aliased(void) {
  int data[4] = {0};
  int *also = data;
  struct part part = {data, 4};
  struct part copy = part;
  int **behind = &also;
  pthread_t thread;
  if (pthread_create(&thread, NULL, add, &part) != 0) // expected-note 3 {{started here is given a part of it}}
    return;
  also[0]++;         // expected-error {{'data' is used by way of 'also' while a thread may still change it}}
  copy.data[0]++;    // expected-error {{'data' is used by way of 'copy' while a thread may still change it}}
  (*behind)[1]++;    // expected-error {{'data' is used by way of 'behind' while a thread may still change it}}
  pthread_join(thread, NULL);
}

void changedWhileRead(void) {
  int data[4] = {0};
  struct view view = {data, 4};
  pthread_t thread;
  if (pthread_create(&thread, NULL, look, &view) != 0) // expected-note 2 {{started here is given a part of it}}
    return;
  memset(data, 0, sizeof data); // expected-error {{'data' is changed while a thread may still read it}}
  struct part part = {data, 4};
  add(&part);
  int *at = data;
  *at = 1; // expected-error {{'data' is changed by way of 'at' while a thread may still read it}}
  pthread_join(thread, NULL);
}

void released(void) {
  int *data = calloc(4, sizeof *data);
  if (data == NULL)
    return;
  struct part part = {data, 4};
  pthread_t thread;
  if (pthread_create(&thread, NULL, add, &part) != 0) { // expected-note {{started here is given a part of it}}
    free(data);
    return;
  }
  free(data); // expected-error {{'data' is used while a thread may still change it}}
  pthread_join(thread, NULL);
}

// Two threads, and nothing says that they have different parts.
void both(void) {
  int data[4] = {0};
  struct whole first = {data};
  struct whole second = {data + 2};
  pthread_t a;
  pthread_t b;
  if (pthread_create(&a, NULL, addTwo, &first) != 0)
    return;
  if (pthread_create(&b, NULL, addTwo, &second) == 0) // expected-error {{the thread is given 'data' to change, and another may still use it [weavec-safe:thread-lent]}}
    pthread_join(b, NULL);
  pthread_join(a, NULL);
}
void otherwise(void) {
  int data[4] = {0};
  struct whole first = {data};
  struct part second = {data + 2, 2};
  pthread_t thread;
  if (pthread_create(&thread, NULL, addTwo, &first) != 0) // expected-note {{started here is given a pointer to it}}
    return;
  add(&second); // expected-error {{'data' is used by way of 'second' while a thread may still change it}}
  pthread_join(thread, NULL);
}

// What a lock guards does not leave it.
struct store {
  pthread_mutex_t lock;
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) data;
  size_t n;
};
struct lent {
  int *WEAVEC_BORROWED WEAVEC_COUNTED_BY(n) data; // expected-note {{own what it points to}}
  size_t n;
};
static void *addLent(void *given) {
  struct lent *lent = given;
  for (size_t i = 0; i < lent->n; i++)
    lent->data[i]++;
  return NULL;
}
void guarded(struct store *store) {
  pthread_mutex_lock(&store->lock);
  struct lent part = {store->data, store->n};
  pthread_t thread;
  if (pthread_create(&thread, NULL, addLent, &part) == 0) // expected-error {{the thread cannot have 'data' in what it is given}}
    pthread_join(thread, NULL);
  pthread_mutex_unlock(&store->lock);
}
// expected-note@* 1+ {{explains this rule}}
// expected-note@* {{1 of 10 errors carry a fix}}
