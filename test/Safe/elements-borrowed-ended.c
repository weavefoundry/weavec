// RFC 0072: such a struct is used no more once what it borrows is released,
// but to release it: `free` reads none of its elements.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include "Inputs/elements-borrowed-ended.h"
// expected-error@+1 {{'h.at' points into what 'n' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int h0(void) { struct holder h = {0}; struct node *n = make(); if (!n) return 0; set(&h, n); free(n); return h.at->value; }
// expected-error@+1 {{'q.items[...]' points into what 'n' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int h1(void) { struct queue q = {0}; struct node *n = make(); if (!n) return 0; push(&q, n); free(n); int r = q.items[0]->value; free(q.items); return r; }
// expected-error@+1 {{'q' points into what 'n' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int h2(void) { struct queue q = {0}; struct node *n = make(); if (!n) return 0; push(&q, n); free(n); int r = top(&q)->value; free(q.items); return r; }
// expected-error@+1 {{'v.items[...].text' points into what 's' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int h3(void) { char *s = strdup("abc"); if (!s) return 0; struct slices v = split(s, 3); free(s); int r = v.count ? v.items[0].text[0] : 0; free(v.items); return r; }
// expected-error@+1 {{'q.items[...]' points into what 'n' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
int h7(void) { struct queue q = {calloc(2, sizeof(struct node *)), 2, 0}; if (!q.items) return 0; struct node *n = make(); if (!n) { free(q.items); return 0; } q.items[0] = n; free(n); int r = q.items[0]->value; free(q.items); return r; }
int k1(void) { struct queue q = {0}; struct node *n = make(); if (!n) return 0; push(&q, n); int r = q.items[0]->value; free(q.items); free(n); return r; }
int k2(void) { char *s = strdup("abc"); if (!s) return 0; struct slices v = split(s, 3); int r = v.count ? v.items[0].text[0] : 0; free(v.items); free(s); return r; }
int h8(void) { char *s = strdup("abc"); if (!s) return 0; struct slices v = split(s, 3); free(s); free(v.items); return 0; }
int h9(void) { struct queue q = {0}; struct node *n = make(); if (!n) return 0; push(&q, n); free(n); free(q.items); return 0; }
