// RFC 0041 §3, §5, rule escape: a parameter is borrowed for the call
// unless WEAVEC_ESCAPES; it is returned only through a lifetimebound
// parameter. The address of a local may be kept, which places the local on
// the heap (§6), but not returned (amendment 20). A function that
// only this file declares is `lifetimebound` without saying so
// (returned-inferred.c).
// RUN: %weavec_cc -fsyntax-only -ferror-limit=0 -Wno-return-stack-address -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include "Inputs/returned.h"
#include <weavec.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

struct list { struct node *head; };
static struct node *last;

WEAVEC_SAFE void store(struct list *l, struct node *n) {
  l->head = n;                    // expected-error {{'n' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  last = n;                       // expected-error {{[weavec-safe:escape]}}
  struct node *local = n;         // a local slot keeps it in the frame
  local->v = 1;
}

WEAVEC_SAFE void push(struct list *l, struct node *WEAVEC_ESCAPES n) {
  n->next = l->head;
  l->head = n;
}

WEAVEC_SAFE struct node *ret(struct node *n) {
  return n;                       // expected-error {{'n' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
}

WEAVEC_SAFE struct node *pass(struct node *n WEAVEC_LIFETIMEBOUND) {
  return n->next ? n : n;
}

WEAVEC_SAFE struct node *through(struct node *m) {
  struct node *p = pass(m);
  return p;                       // expected-error {{'m' is borrowed}}
}

WEAVEC_SAFE void forward(struct list *l, struct node *n) {
  push(l, n);                     // expected-error {{'n' is borrowed for this call and cannot be passed to the escaping parameter 'n'}}
}

// (A local array keeps it for the call: amendment 28.)
WEAVEC_SAFE void aggregate(struct list *l, struct node *n) {
  struct node *pair[2] = {n, n};
  l->head = pair[1];              // expected-error {{'n' is borrowed}}
}

WEAVEC_SAFE int local(struct list *l) {
  struct node mine = {0, 1};
  push(l, &mine);                 // placed on the heap (§6), not an error
  return l->head->v;
}

WEAVEC_SAFE struct node *loaded(struct node *n) {
  return n->next;                 // loaded from memory: not borrowed
}

WEAVEC_SAFE long difference(char *s, char *end) {
  return end - s;                 // an integer carries no pointer
}

WEAVEC_SAFE int *local_result(int x) {
  int v = x;
  return &v;                      // expected-error {{the address of local 'v' cannot be returned: it is gone when 'local_result' returns [weavec-safe:escape]}}
}

WEAVEC_SAFE int *parameter_result(int x) {
  return &x;                      // expected-error {{the address of parameter 'x' cannot be returned}}
}

struct pair { int a[4]; int b; };
WEAVEC_SAFE int *member_result(int x) {
  struct pair v = {{x}, 0};
  return x ? &v.a[1] : 0;         // expected-error {{the address of local 'v'}}
}

WEAVEC_SAFE int *literal_result(int x) {
  return (int[]){x, 2};           // expected-error {{the address of a compound literal cannot be returned}}
}

WEAVEC_SAFE char *stepped_result(int x) {
  char text[8] = "a";
  text[1] = (char)x;
  char *end = text;
  while (*end)
    ++end;
  return end;                     // expected-error {{the address of local 'text'}}
}

WEAVEC_SAFE struct node *passed_result(void) {
  struct node mine = {0, 1};
  return pass(&mine);             // expected-error {{the address of local 'mine'}}
}

struct holder { int n; int *p; };
WEAVEC_SAFE struct holder held_result(int x) {
  int v = x;
  return (struct holder){1, &v};  // expected-error {{the address of local 'v'}}
}

WEAVEC_SAFE int *scoped_result(int x) {
  int *p;
  {
    int v = x;
    p = &v;
  }
  return p;                       // expected-error {{the address of local 'v'}}
}

// A static local lasts, and a pointer that may hold something else as well
// is followed (RFC 0043 amendment 220).
WEAVEC_SAFE int *static_result(int x) {
  static int v;
  v = x;
  return &v;
}

WEAVEC_SAFE int *mixed_result(int *q WEAVEC_LIFETIMEBOUND, int x) {
  int v = x;
  int *p = &v;
  if (*p < 3)
    p = q;
  return p; // expected-error {{'p' may point to local 'v', and cannot be returned: it is gone when 'mixed_result' returns}}
}

WEAVEC_SAFE int *cleared_result(int x) {
  int v = x;
  int *p = &v;
  x = *p;
  p = 0;
  return x ? p : 0;
}

WEAVEC_SAFE long offset_result(int i) {
  int v[4] = {0};
  return &v[i & 3] - v;
}

// What is borrowed stays so on its way: in another parameter, in a local
// whose address was taken, in an array of what a parameter points to, and in
// what the C library returns or stores.
#define TEXT const char *WEAVEC_NULL_TERMINATED
static const char *kept;

WEAVEC_SAFE const char *swapped(TEXT a WEAVEC_LIFETIMEBOUND, TEXT b) {
  a = b;
  return a;                       // expected-error {{'b' is borrowed for this call and cannot be returned}}
}
WEAVEC_SAFE void swapped_kept(const char *WEAVEC_ESCAPES WEAVEC_NULL_TERMINATED a, TEXT b) {
  a = b;
  kept = a;                       // expected-error {{'b' is borrowed for this call and cannot be stored}}
}
void point(const char *WEAVEC_BORROWED *at);
WEAVEC_SAFE void addressed(TEXT a) {
  const char *at = a;
  point(&at);
  kept = at;                      // expected-error {{'a' is borrowed for this call and cannot be stored}}
}
WEAVEC_SAFE const char *array_of(struct name *n) {
  return n->text;                 // expected-error {{'n' is borrowed for this call and cannot be returned}}
}
WEAVEC_SAFE const char *array_bound(struct name *n WEAVEC_LIFETIMEBOUND) {
  return n->text;
}
WEAVEC_SAFE const char *array_static(void) {
  static struct name one = {"one", 3};
  return one.text;
}
WEAVEC_SAFE void found(TEXT a, TEXT set) {
  kept = strchr(a, 'x');          // expected-error {{'a' is borrowed for this call and cannot be stored}}
  kept = strpbrk("a,b", set);     // (nothing of 'set')
}
WEAVEC_SAFE const char *found_bound(TEXT a WEAVEC_LIFETIMEBOUND, TEXT b) {
  const char *at = strstr(a, b);
  return at ? at : strrchr(a, '/');
}
WEAVEC_SAFE long parsed(TEXT a) {
  char *end;
  long v = strtol(a, &end, 10);
  if (*end == 0)
    return v;
  kept = end;                     // expected-error {{'a' is borrowed for this call and cannot be stored}}
  return -1;
}
WEAVEC_SAFE const char *token(char *WEAVEC_COUNTED_BY(n) line, char *WEAVEC_COUNTED_BY(n) WEAVEC_ESCAPES other, size_t n) {
  char *save = NULL;
  kept = strtok_r(other, ",", &save);
  kept = strtok_r(NULL, ",", &save);
  char *more = NULL;
  strtok_r(line, ",", &more);
  return strtok_r(NULL, ",", &more); // expected-error {{'line' is borrowed for this call and cannot be returned}}
}
WEAVEC_SAFE char *filled(char *WEAVEC_COUNTED_BY(n) out, size_t n) {
  return memset(out, 0, n);       // expected-error {{'out' is borrowed for this call and cannot be returned}}
}
// The environment's strings are nobody's.
WEAVEC_SAFE const char *home(void) { return getenv("HOME"); }

struct view { const char *WEAVEC_BORROWED text; };
static struct view kept_view;
WEAVEC_SAFE void by_value(struct view v) {
  kept_view = v;                  // expected-error {{'v' is borrowed for this call and cannot be stored}}
  kept = v.text;                  // expected-error {{'v' is borrowed for this call and cannot be stored}}
}
// A struct that points into what it was made from, by a function of the file.
WEAVEC_SAFE static struct view view_of(const char *text) {
  struct view v = {text};
  return v;
}
WEAVEC_SAFE struct view view_twice(TEXT text WEAVEC_LIFETIMEBOUND) {
  return view_of(view_of(text).text);
}
WEAVEC_SAFE struct view view_local(int which) {
  char b[4] = "abc";
  if (which == 0)
    return view_of(b);            // expected-error {{the address of local 'b' cannot be returned: it is gone when 'view_local' returns}}
  if (which == 1)
    return which ? view_of("x") : view_of(b); // expected-error {{the address of local 'b' cannot be returned: it is gone when 'view_local' returns}}
  struct view v = view_of(b);
  return v;                       // expected-error {{'v' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned}}
}
