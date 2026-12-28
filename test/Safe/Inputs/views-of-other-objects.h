#pragma once
#include <stdlib.h>
#include <string.h>
#include <weavec/arena.h>
struct node { struct node *left; const char *name; struct node **WEAVEC_COUNTED_BY(count) kids; size_t count; int *WEAVEC_COUNTED_BY(count) nums; size_t *WEAVEC_COUNTED_BY(count) sizes; char *WEAVEC_COUNTED_BY(count) raw; };
struct store { char own[16]; int n; struct node *last; char *WEAVEC_OWNED text; const char *WEAVEC_BORROWED from; };
struct plain { long n; char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED text; int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) v; };
struct view { long n; const char *WEAVEC_BORROWED WEAVEC_NULL_TERMINATED text; void *WEAVEC_BORROWED user; };
struct view2 { long n; const int *WEAVEC_BORROWED one; };
extern struct node *WEAVEC_BORROWED *dummy;
char *WEAVEC_NULL_TERMINATED text_of(struct store *s WEAVEC_LIFETIMEBOUND);
char *WEAVEC_NULL_TERMINATED ptext(struct plain *s WEAVEC_LIFETIMEBOUND);
char *pbytes(struct plain *s WEAVEC_LIFETIMEBOUND);
int *pints(struct plain *s WEAVEC_LIFETIMEBOUND, int i);
long *plongs(struct plain *s WEAVEC_LIFETIMEBOUND);
unsigned long *pulongs(struct plain *s WEAVEC_LIFETIMEBOUND);
int **vints(struct view2 *s WEAVEC_LIFETIMEBOUND);
int *vint(struct view2 *s WEAVEC_LIFETIMEBOUND);
int *uints(struct view *s WEAVEC_LIFETIMEBOUND);
struct node **snodes(struct store *s WEAVEC_LIFETIMEBOUND);
struct node **pnodes(struct plain *s WEAVEC_LIFETIMEBOUND);
void o1(struct weavec_arena *a);
void o2(struct weavec_arena *a);
void o3(struct weavec_arena *a);
void b1(struct weavec_arena *a);
void o4(struct weavec_arena *a);
void o5(struct weavec_arena *a, struct node *n);
void b2(struct store *s, struct node *n);
void o6(struct plain *s, struct node *n);
void b3(struct plain *s, struct node *n);
void b4(struct plain *s, struct node *n, int k);
void o7(struct plain *s, struct node *n);
void b5(struct plain *s, struct node *n);
void b6(struct view *s, struct node *n);
void b7(struct view2 *s, struct node *n);
void b8(struct store *s, struct node *n);
void o8(struct plain *s, struct node *n);
void b9(struct plain *s, struct node *n);
