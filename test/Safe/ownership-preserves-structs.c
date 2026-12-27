// RFC 0066 amendment 5: a structure made in the function, and a va_list, own
// nothing of what a WEAVEC_PRESERVES parameter leads to.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct stream { const char *msg; void *WEAVEC_OWNED state; };
struct decoder { struct stream rows; int n; char message[64]; char *WEAVEC_OWNED chunk; };
int stream_init(struct stream WEAVEC_OWNED_IF(return == 0) *s);
int stream_from(struct stream WEAVEC_OWNED_IF(return == 0) *s, struct decoder *d);
void stream_swap(struct stream *a, struct stream *b);
void stream_end(struct stream *WEAVEC_DROPS s);
static int fail(struct decoder *d, const char *WEAVEC_NULL_TERMINATED format, ...) __attribute__((format(printf, 2, 3)));
static int fail(struct decoder *d, const char *format, ...) {
  va_list ap;
  va_start(ap, format);
  vsnprintf(d->message, sizeof d->message, format, ap);
  va_end(ap);
  return -1;
}
int ok1(struct decoder *WEAVEC_PRESERVES d, int len) { if (len != 4) return fail(d, "wrong length %d", len); return 0; }
int ok2(struct decoder *WEAVEC_PRESERVES d) {
  struct stream z;
  if (stream_init(&z) != 0) return -1;
  stream_end(&z);
  d->n++;
  return 0;
}
int ok3(struct decoder *WEAVEC_PRESERVES d) {
  struct stream z = {0};
  z.state = malloc(3);
  stream_end(&z);
  d->n++;
  return 0;
}
int ok4(struct decoder *WEAVEC_PRESERVES d) {
  struct stream z = {0}, y = {0};
  stream_swap(&z, &y);
  stream_end(&z);
  stream_end(&y);
  d->n++;
  return 0;
}
void bad1(struct decoder *WEAVEC_PRESERVES d) {
  struct stream z = d->rows;
  d->rows.state = NULL;
// expected-error@+1 {{'d' is WEAVEC_PRESERVES, and 'bad1' calls 'stream_end', which may release what 'd' owns [weavec-safe:owner-path]}}
  stream_end(&z);
}
void bad2(struct decoder *WEAVEC_PRESERVES d) {
  struct stream z = {0};
  z.state = d->rows.state;
  d->rows.state = NULL;
// expected-error@+1 {{'d' is WEAVEC_PRESERVES, and 'bad2' calls 'stream_end', which may release what 'd' owns [weavec-safe:owner-path]}}
  stream_end(&z);
}
void bad3(struct decoder *WEAVEC_PRESERVES d) {
  struct stream z = {0};
// expected-error@+1 {{'d' is WEAVEC_PRESERVES, and 'bad3' calls 'stream_swap', which may release what 'd' owns [weavec-safe:owner-path]}}
  stream_swap(&z, &d->rows);
  stream_end(&z);
}
void bad4(struct decoder *WEAVEC_PRESERVES d) {
  struct stream z;
// expected-error@+1 {{'d' is WEAVEC_PRESERVES, and 'bad4' calls 'stream_from', which may release what 'd' owns [weavec-safe:owner-path]}}
  if (stream_from(&z, d) == 0)
    stream_end(&z);
}
void bad5(struct decoder *WEAVEC_PRESERVES d) {
  struct stream z = {0};
  struct stream *p = &z;
  p->state = d->rows.state;
  d->rows.state = NULL;
// expected-error@+1 {{'d' is WEAVEC_PRESERVES, and 'bad5' calls 'stream_end', which may release what 'd' owns [weavec-safe:owner-path]}}
  stream_end(&z);
}
static void take(struct stream *to, struct stream *from) { to->state = from->state; from->state = NULL; }
void bad6(struct decoder *WEAVEC_PRESERVES d) {
  struct stream z = {0};
  take(&z, &d->rows);
// expected-error@+1 {{'d' is WEAVEC_PRESERVES, and 'bad6' calls 'stream_end', which may release what 'd' owns [weavec-safe:owner-path]}}
  stream_end(&z);
}
void bad7(struct decoder *WEAVEC_PRESERVES d) {
  struct stream z = {0}, y = {0};
  take(&y, &d->rows);
// expected-error@+1 {{'d' is WEAVEC_PRESERVES, and 'bad7' calls 'stream_swap', which may release what 'd' owns [weavec-safe:owner-path]}}
  stream_swap(&z, &y);
  stream_end(&y);
  stream_end(&z);
}
