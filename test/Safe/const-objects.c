// RFC 0067 amendment 21: what is declared `const` does not change: other
// threads read such a member with no lock, and the compiler goes by it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <weavec.h>

struct job {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED const name;
  const int id;
  const char tag[4];
  pthread_mutex_t lock;
};

void rename_(struct job *job) {
  free(job->name);
  *(char *WEAVEC_OWNED *)&job->name = strdup("new"); // expected-error {{a cast removes 'const', and 'name' is declared 'const' [weavec-safe:pointer-cast]}}
}
void number(struct job *job) {
  *(int *)&job->id = 4;            // expected-error {{and 'id' is declared 'const'}}
  *(int *)(const void *)&job->id = 4; // expected-error {{and 'id' is declared 'const'}}
  memset((void *)&job->id, 0, 4);  // expected-error {{and 'id' is declared 'const'}}
  memset((char *)job->tag, 0, 4);  // expected-error {{and 'tag' is declared 'const'}}
}
int local(void) {
  const int limit = 3;
  *(int *)&limit = 4; // expected-error {{and 'limit' is declared 'const'}}
  return limit;
}

// A global is in memory that cannot be written; a pointer to const may lead to
// anything.
static const char head[] = "HTTP/1.1";
void send(struct iovec *WEAVEC_ESCAPES to) {
  to->iov_base = (void *)head;
  to->iov_len = 4;
}
char *second(const char *WEAVEC_NULL_TERMINATED text) {
  return (char *)text;
}
int idOf(const struct job *job) { return *(const int *)&job->id; }
