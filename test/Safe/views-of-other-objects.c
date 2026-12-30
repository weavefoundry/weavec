// RFC 0042 amendment 40: a pointer that a call returns, to a type that is
// neither in the bytes of what the call was given nor behind a member of it
// that is borrowed, is a reference: what an arena gave out goes into another
// object of the arena.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include "Inputs/views-of-other-objects.h"
void o1(struct weavec_arena *a) { struct node *n = weavec_arena_new(a, struct node); n->name = weavec_arena_strdup(a, "x"); }
void o2(struct weavec_arena *a) { struct node *n = weavec_arena_new(a, struct node); n->kids = weavec_arena_array(a, struct node *, 3); n->count = 3; }
void o3(struct weavec_arena *a) { struct node *n = weavec_arena_new(a, struct node); n->nums = weavec_arena_array(a, int, 3); n->count = 3; }
// (By its type a size could be in the bytes of what it was given: that the
// arena's own functions return only what is in its blocks, their bodies say.)
void o9(struct weavec_arena *a) { struct node *n = weavec_arena_new(a, struct node); n->sizes = weavec_arena_array(a, size_t, 3); n->count = 3; }
void o4(struct weavec_arena *a) { struct node *n = weavec_arena_new(a, struct node); char *c = weavec_arena_strdup(a, "x"); n->name = c; }
void o5(struct weavec_arena *a, struct node *n) { n->name = weavec_arena_strdup(a, "x"); }
// expected-error@+1 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b2(struct store *s, struct node *n) { n->name = text_of(s); }
void o6(struct plain *s, struct node *n) { n->name = ptext(s); }
// expected-error@+1 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b3(struct plain *s, struct node *n) { n->name = pbytes(s); }
// expected-error@+1 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b4(struct plain *s, struct node *n, int k) { const char *c = ptext(s); if (k) c = pbytes(s); n->name = c; }
void o7(struct plain *s, struct node *n) { n->nums = pints(s, 0); n->count = 1; }
// expected-error@+1 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b5(struct plain *s, struct node *n) { n->sizes = pulongs(s); n->count = 1; }
// expected-error@+1 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b6(struct view *s, struct node *n) { n->nums = uints(s); n->count = 1; }
// expected-error@+1 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b7(struct view2 *s, struct node *n) { n->nums = vint(s); n->count = 1; }
// expected-error@+1 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b8(struct store *s, struct node *n) { n->kids = snodes(s); n->count = 1; }
void o8(struct plain *s, struct node *n) { n->kids = pnodes(s); n->count = 1; }
// expected-error@+1 {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b9(struct plain *s, struct node *n) { n->raw = (char *)&s->n; n->count = 1; }
