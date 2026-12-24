// RFC 0043 amendment 18: what a safe function of the unit leaves in the
// owners it returns, and below its parameters, is known where it is called.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node { struct node *WEAVEC_OWNED next; char *WEAVEC_OWNED text; int kind; };
struct buf { char *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data; size_t cap; };

// A constructor's node: the fields it left null are.
static struct node *WEAVEC_OWNED new_node(int kind) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    exit(1);
  n->kind = kind;
  return n;
}
struct node *WEAVEC_OWNED text_node(const char *WEAVEC_NULL_TERMINATED s) {
  struct node *n = new_node(1);
  n->text = strdup(s);
  return n;
}
static struct node *WEAVEC_OWNED named_node(const char *WEAVEC_NULL_TERMINATED s) {
  struct node *n = text_node(s);
  if (!n->text) {
    free(n->next);
    free(n);
    return NULL;
  }
  return n;
}
struct node *WEAVEC_OWNED pair(const char *WEAVEC_NULL_TERMINATED s) {
  struct node *n = named_node(s);
  if (!n)
    return NULL;
  n->next = named_node("last");
  n->text = strdup(s); // expected-error {{'n->text' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  return n;
}
// Null on one path only.
static struct node *WEAVEC_OWNED maybe_text(int c) {
  struct node *n = new_node(2);
  if (c)
    n->text = strdup("c");
  return n;
}
struct node *WEAVEC_OWNED over(int c) {
  struct node *n = maybe_text(c);
  n->next = NULL;
  n->text = NULL; // expected-error {{'n->text' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  return n;
}
// Declared only, or replaceable: nothing is known.
struct node *WEAVEC_OWNED other_node(void);
void node_free(struct node *WEAVEC_OWNED n);
__attribute__((weak)) struct node *WEAVEC_OWNED weak_node(void) { return new_node(3); }
void unknown(void) {
  struct node *a = other_node();
  struct node *b = weak_node();
  if (a)
    a->text = NULL; // expected-error {{'a->text' is assigned over}}
  if (b)
    b->text = NULL; // expected-error {{'b->text' is assigned over}}
  node_free(a);
  node_free(b);
}
// It calls itself: nothing is known of the call inside.
static struct node *WEAVEC_OWNED chain(int n) {
  struct node *made = new_node(n);
  if (n > 0)
    made->next = chain(n - 1);
  return made;
}
struct node *WEAVEC_OWNED chained(void) {
  struct node *n = chain(3);
  n->text = strdup("n");
  n->next = NULL; // expected-error {{'n->next' is assigned over}}
  return n;
}
// A struct returned by value.
static struct buf buf_new(void) { return (struct buf){0}; }
static struct buf buf_none(void) {
  struct buf b = buf_new();
  b.cap = 0;
  return b;
}
struct buf buf_make(size_t n) {
  struct buf b = buf_none();
  char *data = calloc(n, 1);
  if (!data)
    return b;
  b.data = data;
  b.cap = n;
  return b;
}
void buf_again(void) {
  struct buf b = buf_make(4);
  b.data = NULL; // expected-error {{'b.data' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  b.cap = 0;
}

// `c ? f() : g()`: an owner, whichever made it.
char *WEAVEC_OWNED unquote(const char *WEAVEC_NULL_TERMINATED text);
char *WEAVEC_OWNED copy(const char *WEAVEC_NULL_TERMINATED text);
void take(char *WEAVEC_OWNED s);
size_t either(const char *WEAVEC_NULL_TERMINATED text) {
  char *value = *text == '"' ? unquote(text) : copy(text);
  size_t n = value ? 1 : 0;
  free(value);
  take(*text ? copy(text) : NULL);
  value = *text ? copy(text) : *text == ' ' ? unquote(text) : NULL;
  return n; // expected-error {{returning while 'value' may still own its block [weavec-safe:owner-leak]}}
}
char *WEAVEC_OWNED either_returned(const char *WEAVEC_NULL_TERMINATED text) {
  return *text ? unquote(text) : copy(text);
}
char either_twice(const char *WEAVEC_NULL_TERMINATED text) {
  char *value = *text == '"' ? unquote(text) : copy(text);
  free(value);
  return value ? value[0] : 0; // expected-error {{'value' is used after it was released by 'free' [weavec-safe:owner-moved]}}
}
void either_borrowed(const char *WEAVEC_NULL_TERMINATED text, char *given) {
  char *value = *text ? copy(text) : given; // expected-error {{the result of 'copy' is an owner and goes through '?:' [weavec-safe:owner-source]}}
  (void)value;
}
struct node *WEAVEC_OWNED either_fresh(int c) {
  struct node *n = c ? new_node(1) : new_node(2);
  n->text = strdup("either");
  return n;
}
struct node *WEAVEC_OWNED either_not(int c) {
  struct node *n = c ? new_node(1) : maybe_text(2);
  n->text = strdup("either"); // expected-error {{'n->text' is assigned over}}
  return n;
}

// A function that leaves the owners below its parameter null says so: the
// fix is certain.
char *WEAVEC_OWNED buf_take(struct buf *b) {
  char *WEAVEC_OWNED text = b->data;
  b->data = NULL;
  b->cap = 0;
  return text;
}
void buf_maybe(struct buf *b, int c) {
  if (c)
    free(buf_take(b));
}
void buf_fill(struct buf *b);
char *WEAVEC_OWNED taken(void) {
  struct buf b = {0};
  buf_fill(&b);
  return buf_take(&b); // expected-error {{returning while 'b.data' may still own its block [weavec-safe:owner-leak]}}
}
// CHECK: error: returning while 'b.data' may still own its block [weavec-safe:owner-leak]
// CHECK: note: fix (certain): declare it 'struct buf *WEAVEC_DROPS b'; it leaves every owner below 'b' null
void not_taken(int c) {
  struct buf b = {0};
  buf_fill(&b);
  buf_maybe(&b, c);
} // expected-error {{'b.data' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
// CHECK: error: 'b.data' goes out of scope while it may still own its block [weavec-safe:owner-leak]
// CHECK-NOT: WEAVEC_DROPS
// CHECK: note: 'b.data' owns a block since here
