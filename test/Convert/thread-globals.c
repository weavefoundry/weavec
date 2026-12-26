// A queue, its statistics and its options in globals: two locks of the file, and
// what `main` sets before the threads start (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define NTHREADS 4
typedef struct job { struct job *next; int id; char *name; } job_t;
static job_t *queue_head;
static job_t *queue_tail;
static int queue_len, done;
static pthread_mutex_t queue_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t queue_cond = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t stats_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { long jobs; long bytes; } stats;
static int nthreads = NTHREADS;
static int verbose = 0;
static void enqueue(int id, const char *name) {
  job_t *j = malloc(sizeof *j);
  if (!j) { perror("malloc"); exit(1); }
  j->id = id; j->name = strdup(name); j->next = NULL;
  pthread_mutex_lock(&queue_lock);
  if (queue_tail) queue_tail->next = j; else queue_head = j;
  queue_tail = j;
  queue_len++;
  pthread_cond_signal(&queue_cond);
  pthread_mutex_unlock(&queue_lock);
}
static job_t *dequeue(void) {
  pthread_mutex_lock(&queue_lock);
  while (!queue_head && !done) pthread_cond_wait(&queue_cond, &queue_lock);
  job_t *j = queue_head;
  if (j) { queue_head = j->next; if (!queue_head) queue_tail = NULL; queue_len--; }
  pthread_mutex_unlock(&queue_lock);
  return j;
}
static void *worker(void *arg) {
  (void)arg;
  job_t *j;
  while ((j = dequeue()) != NULL) {
    size_t n = strlen(j->name);
    if (verbose) fprintf(stderr, "job %d\n", j->id);
    pthread_mutex_lock(&stats_lock);
    stats.jobs++; stats.bytes += (long)n;
    pthread_mutex_unlock(&stats_lock);
    free(j->name); free(j);
  }
  return NULL;
}
int main(int argc, char **argv) {
  int c;
  while ((c = getopt(argc, argv, "vn:")) != -1) {
    if (c == 'v') verbose = 1;
    else if (c == 'n') nthreads = atoi(optarg);
    else return 2;
  }
  if (nthreads < 1 || nthreads > 16) nthreads = 4;
  pthread_t *threads = calloc((size_t)nthreads, sizeof *threads);
  if (!threads) return 1;
  for (int i = 0; i < nthreads; i++) if (pthread_create(&threads[i], NULL, worker, NULL)) { perror("pthread_create"); exit(1); }
  for (int i = 0; i < 100; i++) { char name[32]; snprintf(name, sizeof name, "job-%d", i); enqueue(i, name); }
  pthread_mutex_lock(&queue_lock); done = 1; pthread_cond_broadcast(&queue_cond); pthread_mutex_unlock(&queue_lock);
  for (int i = 0; i < nthreads; i++) pthread_join(threads[i], NULL);
  free(threads);
  printf("%ld jobs, %ld bytes, %d left\n", stats.jobs, stats.bytes, queue_len);
  return 0;
}
