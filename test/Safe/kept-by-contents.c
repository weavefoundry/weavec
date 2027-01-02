// RFC 0069 amendment 5: what a local struct holds, when a call keeps it in the
// struct of a parameter, and what a caller knows then.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct slice { const char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(length) data; size_t length; };
struct request { struct slice method, path; struct slice headers[8]; size_t count; };
static bool take_until(struct slice *rest, char end, struct slice *out) {
  const char *at = memchr(rest->data, end, rest->length);
  if (at == NULL)
    return false;
  size_t n = (size_t)(at - rest->data);
  out->data = rest->data;
  out->length = n;
  rest->length -= n + 1;
  rest->data += n + 1;
  return true;
}
static bool p1(struct slice input, struct request *out) {
  struct slice rest = input;
  return take_until(&rest, ' ', &out->method);
}
static bool p2(struct slice input, struct request *out) {
  struct slice rest = input, line;
  if (!take_until(&rest, '\n', &line))
    return false;
  return take_until(&line, ' ', &out->method);
}
static bool p3(struct slice input, struct request *out) {
  struct slice rest = input, line = {0};
  if (!take_until(&rest, '\n', &line))
    return false;
  out->path = line;
  return true;
}
static bool p4(const char *WEAVEC_COUNTED_BY(n) text, size_t n, struct request *out) {
  struct slice rest = {text, n}, line = {0};
  if (!take_until(&rest, '\n', &line))
    return false;
  out->headers[out->count++] = line;
  return take_until(&rest, '\n', &out->path);
}
static bool p5(struct slice *input, struct request *out) {
  struct slice line;
  if (!take_until(input, '\n', &line))
    return false;
  return take_until(&line, ' ', &out->method);
}
bool user(void) {
  char buffer[] = "a b\nc";
  struct slice in = {buffer, 5};
  struct request r = {0};
  return p1(in, &r) && p2(in, &r) && p3(in, &r) && p4(buffer, 5, &r) && p5(&in, &r);
}
static struct request kept;
bool wrong(void) {
  char buffer[] = "a b\nc";
  struct slice in = {buffer, 5};
// expected-error@+1 {{'in' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be passed to 'p2', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
  return p2(in, &kept);
}
void wrong2(struct request *r) {
  char buffer[] = "a b\nc";
  struct slice in = {buffer, 5};
// expected-error@+1 {{'in' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be passed to 'p3', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
  p3(in, r);
}

struct view { struct slice copy, more[4]; size_t count; };
struct outer { struct slice *WEAVEC_BORROWED inner; };
static void part(const struct slice *s, struct view *v) { v->copy = *s; }
static void add(const struct slice *s, struct view *v) { v->more[v->count++ & 3] = *s; }
static void members(struct slice in, struct view *v) {
  struct slice first = in, second = {0};
  struct view mid = {0};
  part(&first, &mid);
  second = mid.copy;
  part(&second, v);
  add(&second, v);
}
static void elements(struct slice in, struct view *v) {
  struct slice first = in, second = {0};
  struct view mid = {0};
  add(&first, &mid);
  second = mid.more[0];
  add(&second, v);
}
static void e(struct outer *o, struct view *v) {
  struct slice local = *o->inner;
// expected-error@+1 {{'local' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be passed to 'part', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
  part(&local, v);
}
static void f(struct view *v) {
  char text[4] = "abc";
  struct slice local = {text, 3};
// expected-error@+1 {{'local' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be passed to 'part', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
  part(&local, v);
}
static void last(const struct view *from, struct slice *out) { *out = from->more[from->count & 3]; }
static void through(struct view *in, struct slice *out) { struct slice s; last(in, &s); *out = s; }
char u1(char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  struct slice s = {p, n};
  struct view v = {0};
  part(&s, &v);
  free(p);
// expected-error@+1 {{'v.copy.data' points into what 'p' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return v.copy.data[0];
}
char u2(char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  struct slice s = {p, n};
  struct view v = {0};
  members(s, &v);
  free(p);
// expected-error@+1 {{'v.copy.data' points into what 'p' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return v.copy.data[0];
}
char u3(char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  struct slice s = {p, n};
  struct view v = {0};
  elements(s, &v);
  free(p);
// expected-error@+1 {{'v.more[...].data' points into what 'p' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return v.more[0].data[0];
}
char u4(char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  struct slice s = {p, n}, out;
  struct view v = {0};
  elements(s, &v);
  through(&v, &out);
  free(p);
// expected-error@+1 {{'out.data' points into what 'p' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return out.data[0];
}
char u5(char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  struct slice s = {p, n};
  struct slice *q = &s;
  struct view v = {0};
  part(q, &v);
  free(p);
// expected-error@+1 {{'v.copy.data' points into what 'p' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return v.copy.data[0];
}
void lends(struct outer *o, struct view *v) { e(o, v); f(v); }
