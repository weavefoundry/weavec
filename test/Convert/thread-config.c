// A global behind a lock for readers and a writer (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct config { pthread_rwlock_t lock; char *host; int port; };
static struct config config = { .lock = PTHREAD_RWLOCK_INITIALIZER };
static pthread_once_t once = PTHREAD_ONCE_INIT;
static sem_t ready;
static void setup(void) { sem_init(&ready, 0, 0); }
static int config_set(const char *host, int port) {
  char *copy = strdup(host);
  if (copy == NULL) return -1;
  pthread_rwlock_wrlock(&config.lock);
  free(config.host);
  config.host = copy;
  config.port = port;
  pthread_rwlock_unlock(&config.lock);
  return 0;
}
static char *config_host(int *port) {
  char *copy = NULL;
  pthread_rwlock_rdlock(&config.lock);
  if (config.host != NULL) copy = strdup(config.host);
  *port = config.port;
  pthread_rwlock_unlock(&config.lock);
  return copy;
}
static void *reader(void *arg) {
  (void)arg;
  pthread_once(&once, setup);
  sem_wait(&ready);
  int port = 0;
  char *host = config_host(&port);
  if (host != NULL) printf("%s:%d\n", host, port);
  free(host);
  return NULL;
}
int main(void) {
  pthread_once(&once, setup);
  pthread_t t;
  if (pthread_create(&t, NULL, reader, NULL) != 0) return 1;
  int bad = config_set("localhost", 80);
  sem_post(&ready);
  pthread_join(t, NULL);
  pthread_rwlock_wrlock(&config.lock);
  free(config.host);
  config.host = NULL;
  pthread_rwlock_unlock(&config.lock);
  return bad;
}
