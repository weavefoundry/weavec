// A merge sort whose halves two threads sort: each has its part of the arrays
// (RFC 0067 §5), and the counts of the parts are in the struct (RFC 0049).
// RUN: %convert %s
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct part {
  int *data;
  int *tmp;
  size_t n;
};
static void merge(int *a, size_t na, int *b, size_t nb, int *out) {
  size_t i = 0, j = 0, k = 0;
  while (i < na && j < nb)
    out[k++] = a[i] <= b[j] ? a[i++] : b[j++];
  while (i < na)
    out[k++] = a[i++];
  while (j < nb)
    out[k++] = b[j++];
}
static void sort(int *data, int *tmp, size_t n) {
  if (n < 2)
    return;
  size_t h = n / 2;
  sort(data, tmp, h);
  sort(data + h, tmp + h, n - h);
  merge(data, h, data + h, n - h, tmp);
  memcpy(data, tmp, n * sizeof *data);
}
static void *worker(void *arg) {
  struct part *p = arg;
  sort(p->data, p->tmp, p->n);
  return NULL;
}
int main(void) {
  enum { N = 1000 };
  static int data[N], tmp[N];
  unsigned x = 7;
  for (int i = 0; i < N; i++) {
    x = x * 1103515245u + 12345u;
    data[i] = (int)(x >> 16) % 1000;
  }
  struct part l = {data, tmp, N / 2},
              r = {data + N / 2, tmp + N / 2, N - N / 2};
  pthread_t a, b;
  if (pthread_create(&a, NULL, worker, &l))
    return 1;
  if (pthread_create(&b, NULL, worker, &r)) {
    pthread_join(a, NULL);
    return 1;
  }
  pthread_join(a, NULL);
  pthread_join(b, NULL);
  merge(data, N / 2, data + N / 2, N - N / 2, tmp);
  for (int i = 1; i < N; i++)
    if (tmp[i - 1] > tmp[i])
      return 2;
  printf("%d %d\n", tmp[0], tmp[N - 1]);
}
