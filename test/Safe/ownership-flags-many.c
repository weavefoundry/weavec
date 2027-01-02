// RFC 0043 amendment 160: a flag says who owns a block in a function that makes
// many tests again: more ways through it than are looked at one by one.
// RUN: %weavec_cc -std=gnu11 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct scanner {
  const char *text;
  int line, column, depth, strict, flow, quoted, error;
};
struct token {
  char *WEAVEC_OWNED handle;
  char *WEAVEC_OWNED prefix;
};
int name_of(struct scanner *s, char *WEAVEC_OWNED_IF(return != 0) *name);
static int directive(struct scanner *s, char *WEAVEC_OWNED *handle,
                     char *WEAVEC_OWNED *prefix) {
  char *a = NULL;
  char *b = NULL;
  if (!name_of(s, &a))
    return 0;
  if (!name_of(s, &b)) {
    free(a);
    return 0;
  }
  *handle = a;
  *prefix = b;
  return 1;
}

// `line`, `column` and the others are each tested twice, in any combination.
int scan(struct scanner *s, struct token *out, int kind) {
  char *handle = NULL, *prefix = NULL;
  int is_tag = 0;
  int n = 0;
  if (kind == 1) {
    if (!directive(s, &handle, &prefix))
      goto error;
    is_tag = 1;
  }
  if (s->line)
    n++;
  if (s->column)
    n++;
  if (s->depth)
    n++;
  if (s->strict)
    n++;
  if (s->flow)
    n++;
  if (s->quoted)
    n++;
  if (s->line && s->column && s->depth && s->strict && s->flow && s->quoted)
    n = 0;
  if (n == 5)
    goto error;
  if (is_tag) {
    free(out->handle);
    free(out->prefix);
    out->handle = handle;
    out->prefix = prefix;
  } else {
    n--;
  }
  return n;
error:
  free(prefix);
  free(handle);
  return 0;
}
int wrong(struct scanner *s, int kind) {
  char *handle = NULL, *prefix = NULL;
  int is_tag = 0;
  int n = 0;
  if (kind == 1) {
    if (!directive(s, &handle, &prefix))
      return 0;
    is_tag = 1;
  }
  if (s->line)
    n++;
  if (s->column)
    n++;
  if (s->depth)
    n++;
  if (s->strict)
    n++;
  if (s->flow)
    n++;
  if (s->quoted)
    n++;
  if (s->line && s->column && s->depth && s->strict && s->flow && s->quoted)
    n = 0;
  if (is_tag)
    free(handle);
  return n; // expected-error {{returning while 'prefix' may still own its block}}
}

// What nothing asks for any more does not keep the ways apart.
int over(struct scanner *s, int own) {
  char *t = NULL;
  int n = 0;
  if (own && !(t = malloc(8)))
    return 0;
#define TWICE(x)                                                               \
  if (x)                                                                       \
    n++;                                                                       \
  if (x)                                                                       \
    n--;
  TWICE(s->line)
  TWICE(s->column)
  TWICE(s->depth)
  TWICE(s->strict)
  TWICE(s->flow)
  TWICE(s->quoted)
  if (own)
    free(t);
  return n;
}
