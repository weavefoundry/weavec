// RFC 0043, amendment 204: a call that releases what an operand beside it, in one
// expression, points into.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
struct node { char *WEAVEC_OWNED name; int n; struct node *WEAVEC_OWNED next; };
void node_free(struct node *WEAVEC_OWNED p);
static int release(struct node *WEAVEC_OWNED p) { int n = p->n; node_free(p); return n; }
static int drop(struct node *p) { free(p->name); p->name = NULL; return 1; }
static int take(const char *s, int n) { return s ? s[0] + n : n; }
static int two(const struct node *a, int n) { return a->n + n; }
struct node *WEAVEC_OWNED make(void);
// expected-error@+1 {{'p->name' points into what 'p' owns, which 'release' may release or replace before it is used [weavec-safe:stale-borrow]}}
int a1(void) { struct node *p = make(); if (!p) return 0; return take(p->name, release(p)); }
// expected-error@+1 {{'p' is used in the expression in which 'release' may release it [weavec-safe:stale-borrow]}}
int a2(void) { struct node *p = make(); if (!p) return 0; return two(p, release(p)); }
// expected-error@+1 {{'p->name' points into what 'p' owns, which 'drop' may release or replace before it is used [weavec-safe:stale-borrow]}}
int a3(void) { struct node *p = make(); if (!p) return 0; int r = take(p->name, drop(p)); release(p); return r; }
// expected-error@+1 {{'p' is used after it was moved to 'release' [weavec-safe:owner-moved]}}
int a5(void) { struct node *p = make(); if (!p) return 0; int r = release(p) + p->n; return r; }
int a6(void) { struct node *p = make(); if (!p) return 0; int r = drop(p) + (p->name != NULL); release(p); return r; }
int a7(void) { struct node *p = make(); if (!p) return 0; int r = strlen(p->name) + drop(p); release(p); return r; }
// expected-error@+1 {{'s' was taken from 'p' before the call to 'drop', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
int a8(void) { struct node *p = make(); if (!p) return 0; char *s = p->name; int r = (drop(p), s[0]); release(p); return r; }
// expected-error@+1 {{'p->name' points into what 'p' owns, which 'drop' may release or replace before it is used [weavec-safe:stale-borrow]}}
int a9(void) { struct node *p = make(); if (!p) return 0; int r = printf("%s %d\n", p->name, drop(p)); release(p); return r; }
int b1(void) { struct node *p = make(); if (!p) return 0; int a[4] = {0}; a[drop(p) & 3] = p->name ? 1 : 0; int r = a[1]; release(p); return r; }
// expected-error@+1 {{'p->name' points into what 'p' owns, which 'drop' may release or replace before it is used [weavec-safe:stale-borrow]}}
int b2(void) { struct node *p = make(); if (!p) return 0; int r = p->name[drop(p) - 1]; release(p); return r; }
// expected-error@+1 {{'p->name' points into what 'p' owns, which 'drop' may release or replace before it is used [weavec-safe:stale-borrow]}}
int b3(void) { struct node *p = make(); if (!p) return 0; int r = *(p->name + (drop(p) - 1)); release(p); return r; }
// expected-error@+1 {{'p' is used after it was moved to 'release' [weavec-safe:owner-moved]}}
int b5(void) { struct node *p = make(); if (!p) return 0; p->n = release(p); return 0; }
// expected-error@+1 {{'p ? p->name : ""' points into what 'p' owns, which 'drop' may release or replace before it is used [weavec-safe:stale-borrow]}}
int b6(void) { struct node *p = make(); if (!p) return 0; int r = take(p ? p->name : "", drop(p)); release(p); return r; }
// expected-error@+1 {{'p->name' points into what 'p' owns, which 'drop' may release or replace before it is used [weavec-safe:stale-borrow]}}
int b7(void) { struct node *p = make(); if (!p) return 0; const char *t[2] = {p->name, drop(p) ? "a" : "b"}; int r = t[0][0]; release(p); return r; }
struct item { char *WEAVEC_OWNED key; int n; struct item *WEAVEC_OWNED next; };
struct list { struct item *WEAVEC_OWNED head; size_t count; };
struct item *WEAVEC_OWNED item_new(const char *key);
void item_free(struct item *WEAVEC_OWNED it);
void list_add(struct list *l, struct item *WEAVEC_OWNED it);
size_t list_count(const struct list *l);
int list_drop(struct list *l);
static int count(struct list *l) { return (int)++l->count; }
static int both(const struct list *l, int n) { return (int)l->count + n; }
static int key_of(const char *k, int n) { return k[0] + n; }
int g1(struct list *l) { list_add(l, item_new("a")); return both(l, count(l)); }
int g2(struct list *l) { return both(l, list_drop(l)); }
int g3(struct list *l) { return l->head ? key_of(l->head->key, count(l)) : 0; }
int g4(struct list *l) { return l->head ? key_of(l->head->key, (int)list_count(l)) : 0; }
void g5(struct list *l, struct item *it) { printf("%s %d %zu\n", it->key, it->n, list_count(l)); }
char *WEAVEC_OWNED dup2(const char *a, const char *b) { size_t n = strlen(a); char *r = malloc(n + strlen(b) + 1); if (!r) return NULL; memcpy(r, a, n); strcpy(r + n, b); return r; }
int g6(struct item *a, struct item *b) { free(b->key); b->key = NULL; return key_of(a->key, 1); }
static int set(struct item *a, const char *k) { free(a->key); a->key = strdup(k); return a->key != NULL; }
int g8(void) { struct item *a = item_new("a"), *b = item_new("b"); int r = a && b ? key_of(a->key, set(b, "x")) : 0; item_free(a); item_free(b); return r; }
// expected-error@+1 {{'a->key + 1' points into what 'a' owns, and 'set' may release that through argument 1 [weavec-safe:call-alias]}}
int g9(struct item *a) { return set(a, a->key + 1); }
int h1(struct item *a) { int n = set(a, "x") ? a->key[0] : 0; return n; }
int h2(struct item *a) { return set(a, "x") + key_of(a->key, 1); }
int h3(struct item *a) { return set(a, "x") && a->key[0] == 'x'; }
static struct item *WEAVEC_OWNED pop(struct list *l) { struct item *it = l->head; if (it) { l->head = it->next; it->next = NULL; } return it; }
static void move(struct list *to, struct item *WEAVEC_OWNED it) { if (it) { it->next = to->head; to->head = it; } }
void h4(struct list *a, struct list *b) { move(a, pop(b)); }
void h5(struct list *a) { move(a, pop(a)); }
void h6(struct list *a) { list_add(a, pop(a)); }
void h7(struct list *a, char *buf, size_t n) { snprintf(buf, n, "%d", list_drop(a)); }
struct view { const char *WEAVEC_BORROWED at; size_t len; };
static struct view view_of(const struct node *p WEAVEC_LIFETIMEBOUND) { return (struct view){p->name, 1}; }
static int see(struct view v, int n) { return v.at ? v.at[0] + n : n; }
static int see2(int n, struct view v) { return v.at ? v.at[0] + n : n; }
// expected-error@+1 {{'v' was taken from 'p' before the call to 'drop', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
int v0(void) { struct node *p = make(); if (!p) return 0; struct view v = view_of(p); int n = drop(p); int r = see(v, n); release(p); return r; }
// expected-error@+1 {{'view_of(p)' points into what 'p' owns, which 'drop' may release or replace before it is used [weavec-safe:stale-borrow]}}
int v1(void) { struct node *p = make(); if (!p) return 0; int r = see(view_of(p), drop(p)); release(p); return r; }
// expected-error@+1 {{'view_of(p)' points into what 'p' owns, which 'drop' may release or replace before it is used [weavec-safe:stale-borrow]}}
int v2(void) { struct node *p = make(); if (!p) return 0; int r = see2(drop(p), view_of(p)); release(p); return r; }
// expected-error@+1 {{'v' points into what 'p' owns, which 'drop' may release or replace before it is used [weavec-safe:stale-borrow]}}
int v3(void) { struct node *p = make(); if (!p) return 0; struct view v = view_of(p); int r = see(v, drop(p)); release(p); return r; }
// expected-error@+1 {{'(struct view){p->name, 1}' points into what 'p' owns, which 'drop' may release or replace before it is used [weavec-safe:stale-borrow]}}
int v4(void) { struct node *p = make(); if (!p) return 0; int r = see((struct view){p->name, 1}, drop(p)); release(p); return r; }
// expected-error@+1 {{'(struct view){v.at, 1}' points into what 'p' owns, which 'drop' may release or replace before it is used [weavec-safe:stale-borrow]}}
int v5(void) { struct node *p = make(); if (!p) return 0; struct view v = view_of(p); int r = see((struct view){v.at, 1}, drop(p)); release(p); return r; }
int v6(void) { struct node *p = make(); if (!p) return 0; int r = see(view_of(p), p->n); release(p); return r; }
