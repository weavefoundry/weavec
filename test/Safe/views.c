// RFC 0041 amendment 23, RFC 0043 amendment 21: a struct with WEAVEC_BORROWED
// fields is a value: returned, passed and copied with what it borrows, which
// is what the function's parameters say; and what a local one holds ends as a
// borrow local does.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include "Inputs/views.h"
#include <stdlib.h>
#include <string.h>

// Returned by value.
struct view literal(TEXT text) {
  if (!*text)
    return (struct view){.text = text};
  return (struct view){.text = text + 1, .n = 1};
}
struct view in_local(TEXT text) {
  struct view v = {0};
  const char *at = strchr(text, ':');
  v.text = at ? at : text;
  v.n = look(&v);
  struct view copy;
  copy = v;
  return copy;
}
struct view constant(void) {
  struct view v = {0};
  v.text = "constant";
  return v;
}
struct views both(TEXT a, TEXT b) {
  struct views two = {0};
  two.a = view_of(a);
  two.b.n = *b;
  if (two.b.n)
    return two;
  two.b.text = b;
  return two; // expected-error@-2 {{'b' is borrowed for this call and cannot be returned [weavec-safe:escape]}} expected-error {{'b' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
}
struct view unsaid(TEXT text) {
  return (struct view){.text = text}; // expected-error {{'text' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
}
struct view of_local(TEXT text) {
  char copy[4] = "abc";
  struct view v = {*text ? text : copy, 0};
  return v; // expected-error {{'v' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
}
struct view of_owner(void) {
  char *copy = strdup("abc");
  struct view v = {copy, 0};
  free(copy);
  return v; // expected-error {{'v' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}} expected-error {{'v' points into what 'copy' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
// (What 'init' puts in it, the caller of 'init' does not know.)
struct view written(TEXT text) {
  struct view v = {text, 0};
  init(&v, "x");
  return v; // expected-error {{'v' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
}
struct view copied(const struct view *v) {
  return *v; // expected-error {{'v' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
}
// Nothing says so of one only this file declares.
static struct view inferred(TEXT text) {
  struct view v = view_of(text);
  return v;
}

// Kept past the call.
void keeps(TEXT text, struct view *given) {
  struct view list[2] = {{text, 0}, {text, 1}};
  shown = list[0]; // expected-error {{'text' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  shown = *given; // expected-error {{'given' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  shown = (struct view){text, 0}; // expected-error {{'text' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  shown_at = &(struct view){text, 0}; // expected-error {{'text' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  shown_text = view_of(text).text; // expected-error {{'text' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  use((struct view){text, 0});
  use(inferred(text));
}

// Used after what it points into was given up.
#define BLOCK(name)                                                            \
  char *name = strdup("abc");                                                  \
  if (!name)                                                                   \
  return 0
int field(void) {
  BLOCK(b);
  struct view v = {b, 1};
  free(b);
  return v.n + *v.text; // expected-error {{'v.text' points into what 'b' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int passed(int by_value) {
  BLOCK(b);
  struct view v = {0};
  v.text = b;
  sink(b);
  if (by_value)
    use(v); // expected-error {{'v' points into what 'b' owned before it was moved to 'sink' [weavec-safe:stale-borrow]}}
  return look(&v); // expected-error {{'v' points into what 'b' owned before it was moved to 'sink' [weavec-safe:stale-borrow]}}
}
int changed(void) {
  BLOCK(b);
  struct view v = {b, 1};
  free(b);
  return next(&v); // expected-error {{'v' points into what 'b' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int from_calls(struct named *n) {
  struct view v = name_of(n);
  struct views two = {.b = v};
  const char *at = rest(&two.b);
  int r = look(&two.b);
  free(n->name);
  n->name = NULL;
  r += two.b.n;
  r += two.b.text ? 1 : 0; // expected-error {{'two.b.text' points into what 'n->name' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return r + *at; // expected-error {{'at' points into what 'n->name' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int element(void) {
  BLOCK(b);
  struct view list[2] = {{"x", 0}, {b, 1}};
  free(b);
  return sum(list, 2); // expected-error {{'list' points into what 'b' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int one_path(int k) {
  BLOCK(b);
  struct view v = {"x", 0};
  if (k)
    init(&v, b);
  free(b);
  return look(&v); // expected-error {{'v' points into what 'b' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}

// Given another value first, or the block has a new owner.
int in_loop(int k) {
  struct view v;
  int r = 0;
  while (k--) {
    BLOCK(b);
    init(&v, b);
    r += next(&v) + look(&v);
    free(b);
  }
  return r;
}
int again(void) {
  BLOCK(b);
  struct view v = {b, 1}, w = v;
  free(b);
  v = (struct view){0};
  v.text = "x";
  memset(&w, 0, sizeof w);
  return look(&v) + look(&w);
}
int moved(struct named *n) {
  BLOCK(b);
  struct view v = {b, 0};
  free(n->name);
  n->name = b;
  return look(&v);
}
int other_half(void) {
  BLOCK(b);
  struct views two = {{b, 1}, {"y", 1}};
  free(b);
  return look(&two.b);
}
