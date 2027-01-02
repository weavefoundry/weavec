// RFC 0043 amendment 161: a block that a function of another file left in a
// local, and that a function of this file puts where its own caller says, is
// the caller's.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

int name_of(int s, char *WEAVEC_OWNED_IF(return != 0) *name);

static int one(int s, char *WEAVEC_OWNED *out) {
  char *name = NULL;
  if (!name_of(s, &name))
    return 0;
  *out = name;
  return 1;
}
static int two(int s, char *WEAVEC_OWNED *a, char *WEAVEC_OWNED *b) {
  char *x = NULL, *y = NULL;
  if (!name_of(s, &x))
    return 0;
  if (!name_of(s, &y)) {
    free(x);
    return 0;
  }
  *a = x;
  *b = y;
  return 1;
}
static int passes(int s, char *WEAVEC_OWNED *out) { return name_of(s, out); }

int lost(int s) {
  char *name = NULL;
  if (!one(s, &name))
    return 0;
  return s; // expected-error {{returning while 'name' may still own its block}}
}
int untested(int s) {
  char *name = NULL;
  one(s, &name);
  return s; // expected-error {{returning while 'name' may still own its block}}
}
int one_of_two(int s) {
  char *handle = NULL, *prefix = NULL;
  if (!two(s, &handle, &prefix))
    return 0;
  free(handle);
  return s; // expected-error {{returning while 'prefix' may still own its block}}
}
int passed(int s) {
  char *name = NULL;
  if (!passes(s, &name))
    return 0;
  return s; // expected-error {{returning while 'name' may still own its block}}
}
int released(int s) {
  char *handle = NULL, *prefix = NULL;
  if (!two(s, &handle, &prefix))
    return 0;
  free(handle);
  free(prefix);
  return s;
}
