// RFC 0043 amendment 26: what a call leaves in the owners of a struct it was
// given, by its result.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct doc {
  char *WEAVEC_OWNED title;
  char *WEAVEC_OWNED body;
};
struct stack {
  int *WEAVEC_OWNED data;
  size_t cap;
};

static void doc_free(struct doc *WEAVEC_DROPS d) {
  free(d->title);
  free(d->body);
  *d = (struct doc){0};
}
// Everything or nothing.
static int doc_open(struct doc *d, const char *WEAVEC_NULL_TERMINATED text) {
  memset(d, 0, sizeof *d);
  if (!*text)
    return -1;
  d->title = strdup(text);
  d->body = strdup(text);
  if (!d->title || !d->body)
    goto fail;
  return 0;
fail:
  doc_free(d);
  return -2;
}
static int stack_open(struct stack *s, size_t n) {
  memset(s, 0, sizeof *s);
  s->data = calloc(n, sizeof *s->data);
  s->cap = n;
  return s->data ? 0 : -1;
}
static bool stack_ok(struct stack *s, size_t n) {
  s->data = calloc(n, sizeof *s->data);
  s->cap = n;
  return s->data != NULL;
}
// Its result is another function's.
static int doc_make(struct doc *d) { return doc_open(d, "x"); }
// It leaves something when it fails.
static int half_open(struct doc *d) {
  *d = (struct doc){0};
  d->title = strdup("a");
  d->body = strdup("b");
  return d->title && d->body ? 0 : -1;
}

int direct(void) {
  struct doc d;
  if (doc_open(&d, "a"))
    return 1;
  doc_free(&d);
  if (doc_open(&d, "a") != 0)
    return 1;
  doc_free(&d);
  if (doc_open(&d, "a") < 0)
    return 1;
  doc_free(&d);
  if (0 > doc_open(&d, "a"))
    return 1;
  doc_free(&d);
  if (doc_open(&d, "a") == 0)
    doc_free(&d);
  if (!doc_make(&d))
    doc_free(&d);
  return 0;
}
int stored(void) {
  struct doc d;
  int rc = doc_open(&d, "a");
  if (rc < 0)
    return rc;
  doc_free(&d);
  if ((rc = doc_open(&d, "b")) != 0)
    return rc;
  doc_free(&d);
  return 0;
}
int conditions(void) {
  struct stack s;
  if (stack_open(&s, 4) != 0)
    return 1;
  free(s.data);
  if (!stack_ok(&s, 4))
    return 1;
  free(s.data);
  return 0;
}

int wrong_way(void) {
  struct doc d;
  if (doc_open(&d, "a") == 0)
    return 1; // expected-error {{returning while 'd.title' may still own its block}} expected-error {{returning while 'd.body' may still own its block}}
  return 0;
}
int half(void) {
  struct doc d;
  if (half_open(&d) != 0)
    return 1; // expected-error {{returning while 'd.title' may still own its block}} expected-error {{returning while 'd.body' may still own its block}}
  doc_free(&d);
  return 0;
}
int another_result(int c) {
  struct doc d;
  int rc = doc_open(&d, "a");
  if (c)
    rc = -1;
  if (rc != 0)
    return 1; // expected-error {{returning while 'd.title' may still own its block}} expected-error {{returning while 'd.body' may still own its block}}
  doc_free(&d);
  return 0;
}
int filled_since(void) {
  struct doc d;
  int rc = doc_open(&d, "a");
  if (!d.title)
    d.title = strdup("b");
  if (rc != 0)
    return 1; // expected-error {{returning while 'd.title' may still own its block}}
  doc_free(&d);
  return 0;
}
