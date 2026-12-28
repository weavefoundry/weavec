// A function that gives up the element at one of its parameters (`take(c, 4)`)
// leaves what is borrowed from another element as it is (RFC 0043, amendment
// 207).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -w -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct str {
  size_t length;
};
struct command {
  size_t count;
  struct str *WEAVEC_OWNED args[8];
  struct str *WEAVEC_OWNED name;
};
int put(const struct str *a, struct str *WEAVEC_OWNED b);
int use(const struct str *a);

static struct str *WEAVEC_OWNED take(struct command *c, size_t i) {
  struct str *arg = c->args[i];
  c->args[i] = NULL;
  return arg;
}
static void drop(struct command *c, size_t i) {
  free(c->args[i]);
  c->args[i] = NULL;
}
int beside(struct command *c) { return put(c->args[3], take(c, 4)); }
int before(struct command *c, size_t i) {
  struct str *a = c->args[i];
  drop(c, i + 1);
  return use(a);
}

// The same element, or one that is not known to be another.
int same(struct command *c) {
  struct str *a = c->args[4];
  drop(c, 4);
// expected-error@+1 {{'a' was taken from 'c' before the call to 'drop', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
  return use(a);
}
int any(struct command *c, size_t i, size_t j) {
  struct str *a = c->args[i];
  drop(c, j);
// expected-error@+1 {{'a' was taken from 'c' before the call to 'drop', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
  return use(a);
}
int stepped(struct command *c, size_t i) {
  struct str *a = c->args[i];
  i--;
  drop(c, i + 1);
// expected-error@+1 {{'a' was taken from 'c' before the call to 'drop', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
  return use(a);
}
int both(struct command *c) {
  struct str *a = c->args[3];
  drop(c, 4);
  drop(c, 3);
// expected-error@+1 {{'a' was taken from 'c' before the call to 'drop', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
  return use(a);
}

// Functions that change more than the element at the parameter's value.
static void drop_next(struct command *c, size_t i) {
  i++;
  free(c->args[i]);
  c->args[i] = NULL;
}
int next(struct command *c) {
  struct str *a = c->args[4];
  drop_next(c, 3);
// expected-error@+1 {{'a' was taken from 'c' before the call to 'drop_next', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
  return use(a);
}
static void drop_first(struct command *c, size_t i) {
  free(c->args[i]);
  c->args[i] = NULL;
  free(c->args[0]);
  c->args[0] = NULL;
}
int first(struct command *c) {
  struct str *a = c->args[0];
  drop_first(c, 3);
// expected-error@+1 {{'a' was taken from 'c' before the call to 'drop_first', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
  return use(a);
}
static void drop_name(struct command *c, size_t i) {
  free(c->args[i]);
  c->args[i] = NULL;
  free(c->name);
  c->name = NULL;
}
int name(struct command *c) {
  struct str *a = c->name;
  drop_name(c, 3);
// expected-error@+1 {{'a' was taken from 'c' before the call to 'drop_name', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
  return use(a);
}
static void swap(struct command *c, size_t i, size_t j) {
  struct str *t = c->args[i];
  c->args[i] = c->args[j];
  c->args[j] = t;
}
int swapped(struct command *c) {
  struct str *a = c->args[3];
  swap(c, 3, 4);
  drop(c, 4);
// expected-error@+1 {{'a' was taken from 'c' before the call to 'drop', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
  return use(a);
}
static void drop_other(struct command *c, struct command *d, size_t i) {
  c = d;
  free(c->args[i]);
  c->args[i] = NULL;
}
int other(struct command *c, struct command *d) {
  struct str *a = c->args[3];
  drop_other(d, c, 3);
// expected-error@+1 {{'a' was taken from 'c' before the call to 'drop_other', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
  return use(a);
}
// 257 is 1 there.
static void drop_byte(struct command *c, unsigned char i) {
  free(c->args[i]);
  c->args[i] = NULL;
}
int byte(struct command *c) {
  struct str *a = c->args[1];
  drop_byte(c, 257);
// expected-error@+1 {{'a' was taken from 'c' before the call to 'drop_byte', which may release or replace what 'c' owns [weavec-safe:stale-borrow]}}
  return use(a);
}
