// Threads that each fill their own part of one array (RFC 0067 §5).
// RUN: %convert %s
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct part {
  int *out;
  size_t n;
  int from;
};
static void *fill(void *given) {
  struct part *p = given;
  for (size_t i = 0; i < p->n; i++)
    p->out[i] = p->from + (int)i;
  return NULL;
}
int main(void) {
  enum { N = 1000, T = 4 };
  int *all = calloc(N, sizeof *all);
  if (all == NULL)
    return 1;
  struct part parts[T];
  pthread_t threads[T];
  int started = 0;
  const size_t step = N / T;
  for (int i = 0; i < T; i++) {
    parts[i] = (struct part){all + (size_t)i * step, 250, i * 250};
    if (pthread_create(&threads[i], NULL, fill, &parts[i]) != 0)
      break;
    started++;
  }
  long sum = 0;
  for (int i = 0; i < started; i++) {
    pthread_join(threads[i], NULL);
    for (size_t k = 0; k < parts[i].n; k++)
      sum += parts[i].out[k];
  }
  printf("%ld %d\n", sum, all[999]);
  free(all);
  return 0;
}
