// RFC 0067 amendment 22: a member that owns a block needs no lock either, if
// nothing in the file changes it, or what is in the block, once other threads
// have the object.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct job {
  pthread_mutex_t lock;
  int id;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(4) state;
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(4) note;
};

struct job *WEAVEC_OWNED newJob(const char *WEAVEC_NULL_TERMINATED name) {
  struct job *job = calloc(1, sizeof *job);
  if (!job)
    return NULL;
  // (Nobody else has it yet.)
  job->name = strdup(name);
  job->state = calloc(4, 1);
  job->note = calloc(4, 1);
  pthread_mutex_init(&job->lock, NULL);
  return job;
}
void freeJob(struct job *WEAVEC_OWNED job) {
  pthread_mutex_destroy(&job->lock);
  free(job->name);
  free(job->state);
  free(job->note);
  free(job);
}
size_t nameLength(const struct job *job) { return strlen(job->name); }
char first(struct job *job) { return job->name[0]; }
int isNamed(struct job *job, const char *WEAVEC_NULL_TERMINATED name) {
  const char *own = job->name;
  return own != NULL && strcmp(own, name) == 0;
}

// Its text changes, under the lock.
void shout(struct job *job) {
  pthread_mutex_lock(&job->lock);
  if (job->state && job->state[0])
    job->state[0] = 'N';
  pthread_mutex_unlock(&job->lock);
}
char stateOf(const struct job *job) {
  return job->state[0]; // expected-error {{'job->state' is used and 'job->lock' is not held here [weavec-safe:lock-held]}}
}

// So does this one's, by way of a local, whichever it is.
void mark(struct job *job, int which) {
  pthread_mutex_lock(&job->lock);
  char other[4] = "abc";
  char *text = which ? job->note : other;
  if (text && text[0])
    text[0] = '+';
  pthread_mutex_unlock(&job->lock);
}
char noteOf(const struct job *job) {
  return job->note[0]; // expected-error {{'job->note' is used and 'job->lock' is not held here [weavec-safe:lock-held]}}
}
