// A thread that reads settled members and an atomic flag, with no lock (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
struct ticker { atomic_bool stop; atomic_long ticks; pthread_t thread; unsigned every; };
static void *tick(void *arg) {
  struct ticker *t = arg;
  while (!t->stop) { t->ticks++; usleep(t->every); }
  return NULL;
}
static struct ticker *ticker_start(unsigned every) {
  struct ticker *t = calloc(1, sizeof *t);
  if (t == NULL) return NULL;
  t->every = every;
  if (pthread_create(&t->thread, NULL, tick, t) != 0) { free(t); return NULL; }
  return t;
}
static long ticker_stop(struct ticker *t) {
  t->stop = true;
  pthread_join(t->thread, NULL);
  long ticks = t->ticks;
  free(t);
  return ticks;
}
int main(void) {
  struct ticker *t = ticker_start(100);
  if (t == NULL) return 1;
  while (t->ticks == 0) usleep(100);
  puts(ticker_stop(t) > 0 ? "ticked" : "no");
  return 0;
}
