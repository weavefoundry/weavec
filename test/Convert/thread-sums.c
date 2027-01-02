// Threads that are each lent one element of an array (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
struct task {
  const int *data;
  size_t n;
  long sum;
};
static void *run(void *arg) {
  struct task *t = arg;
  long sum = 0;
  for (size_t i = 0; i < t->n; i++)
    sum += t->data[i];
  t->sum = sum;
  return NULL;
}
static long parallel_sum(const int *data, size_t n) {
  enum { THREADS = 4 };
  pthread_t threads[THREADS];
  struct task tasks[THREADS];
  size_t part = n / THREADS;
  int started = 0;
  for (int i = 0; i < THREADS; i++) {
    size_t from = (size_t)i * part;
    size_t count = i == THREADS - 1 ? n - from : part;
    tasks[i] = (struct task){.data = data + from, .n = count, .sum = 0};
    if (pthread_create(&threads[i], NULL, run, &tasks[i]) != 0)
      break;
    started++;
  }
  long total = 0;
  for (int i = 0; i < started; i++) {
    pthread_join(threads[i], NULL);
    total += tasks[i].sum;
  }
  return total;
}
int main(void) {
  int data[1000];
  for (int i = 0; i < 1000; i++)
    data[i] = i;
  printf("%ld\n", parallel_sum(data, 1000));
  return 0;
}
