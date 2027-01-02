// RFC 0067 amendment 35: a global of the C library that the program declares
// itself, as the manual page says, may be read by a thread.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <pthread.h>
#include <stdio.h>
#include <weavec.h>
extern char **environ;
extern char **names;
static void *work(void *unused) {
  for (char **e = environ; *e; e++)
    puts(*e);
  return NULL;
}
static void *bad(void *unused) {
// expected-error@+1 {{'names' may be used by two threads at once, in 'bad' [weavec-safe:thread-share]}}
  for (char **e = names; *e; e++)
    puts(*e);
  return NULL;
}
int main(void) {
  pthread_t t, u;
  if (pthread_create(&t, NULL, work, NULL) != 0)
    return 1;
  if (pthread_create(&u, NULL, bad, NULL) != 0)
    return pthread_join(t, NULL);
  return pthread_join(t, NULL) + pthread_join(u, NULL);
}
