// A global behind a lock for readers and a writer (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct config { pthread_rwlock_t lock; char *host; int port; };
static struct config config = { .lock = PTHREAD_RWLOCK_INITIALIZER };
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static int ready;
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
  pthread_mutex_lock(&lock);
  while (!ready) pthread_cond_wait(&changed, &lock);
  pthread_mutex_unlock(&lock);
  int port = 0;
  char *host = config_host(&port);
  if (host != NULL) printf("%s:%d\n", host, port);
  free(host);
  return NULL;
}
int main(void) {
  pthread_t t;
  if (pthread_create(&t, NULL, reader, NULL) != 0) return 1;
  int bad = config_set("localhost", 80);
  pthread_mutex_lock(&lock);
  ready = 1;
  pthread_cond_signal(&changed);
  pthread_mutex_unlock(&lock);
  pthread_join(t, NULL);
  pthread_rwlock_wrlock(&config.lock);
  free(config.host);
  config.host = NULL;
  pthread_rwlock_unlock(&config.lock);
  return bad;
}
