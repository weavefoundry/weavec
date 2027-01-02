// Locks in an array, and threads whose handles are in what they are lent (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdio.h>
#define N 5
static pthread_mutex_t forks[N];
struct philosopher { int id; long eaten; pthread_t thread; };
static void *dine(void *arg) {
  struct philosopher *p = arg;
  int left = p->id, right = (p->id + 1) % N;
  int first = left < right ? left : right, second = left < right ? right : left;
  for (int i = 0; i < 100; i++) {
    pthread_mutex_lock(&forks[first]);
    pthread_mutex_lock(&forks[second]);
    p->eaten++;
    pthread_mutex_unlock(&forks[second]);
    pthread_mutex_unlock(&forks[first]);
  }
  return NULL;
}
int main(void) {
  struct philosopher ps[N];
  for (int i = 0; i < N; i++) pthread_mutex_init(&forks[i], NULL);
  int n = 0;
  for (int i = 0; i < N; i++) {
    ps[i].id = i; ps[i].eaten = 0;
    if (pthread_create(&ps[i].thread, NULL, dine, &ps[i]) != 0) break;
    n++;
  }
  long total = 0;
  for (int i = 0; i < n; i++) { pthread_join(ps[i].thread, NULL); total += ps[i].eaten; }
  printf("%ld\n", total);
  for (int i = 0; i < N; i++) pthread_mutex_destroy(&forks[i]);
  return 0;
}
