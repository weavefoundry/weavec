// RFC 0043 §2: a library function that returns its argument (`ptr:is(aN)` in
// the table) gives back the owner it was given, and not a borrow of it.
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

#define TEXT const char *WEAVEC_NULL_TERMINATED
struct entry { char *WEAVEC_OWNED key; char *WEAVEC_OWNED value; };

void *WEAVEC_OWNED WEAVEC_SIZED_BY(size) xmalloc(size_t size) {
  void *p = malloc(size);
  if (p == NULL)
    abort();
  return p;
}
#define copy_of(s) strcpy(xmalloc(strlen(s) + 1), (s))

char *WEAVEC_OWNED returned(TEXT s) { return copy_of(s); }

char *WEAVEC_OWNED moved(TEXT s) {
  const size_t size = strlen(s) + 1;
  char *copy = malloc(size);
  return copy ? memcpy(copy, s, size) : NULL;
}

char *WEAVEC_OWNED tested(TEXT s) {
  const size_t size = strlen(s) + 1;
  char *copy = malloc(size);
  return copy == NULL ? NULL : (char *)memcpy(copy, s, size);
}

// (The block is lost when the condition says nothing of it.)
char *WEAVEC_OWNED other(TEXT s, int wanted) {
  const size_t size = strlen(s) + 1;
  char *copy = malloc(size);
  return wanted ? copy : NULL; // expected-error {{the result of 'other' is an owner and an owner is moved from one owner, not through '?:'}} expected-error {{returning while 'copy' may still own its block}}
}

int stored(struct entry *WEAVEC_ESCAPES e, TEXT s) {
  free(e->key);
  e->key = copy_of(s);
  free(e->value);
  e->value = memset(xmalloc(8), 0, 8);
  return 0;
}

size_t released(TEXT s) {
  char *copy = copy_of(s);
  const size_t length = strlen(copy);
  free(copy);
  return length;
}

size_t leaked(TEXT s) {
  char *copy = copy_of(s);
  return strlen(copy); // expected-error {{returning while 'copy' may still own its block}}
}

void dropped(TEXT s) {
  strcat(copy_of(s), ""); // expected-error {{the result of 'xmalloc' owns a block and is not kept in an owner}}
}

// What only points into its argument does not give it back.
char *WEAVEC_OWNED inside(TEXT s) {
  return strchr(copy_of(s), 'x'); // expected-error {{the result of 'xmalloc' owns a block and is not kept in an owner}} expected-error {{the result of 'inside' is an owner and}}
}
