#pragma once
#include <stdlib.h>
#include <weavec/arena.h>
struct node { int key, value; struct node *next; char *WEAVEC_OWNED text; };
struct graph { struct weavec_arena arena; struct node *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) v; size_t n; };
struct db { int fd; };
struct ref { struct graph *g; };
struct cb { void *user; };
struct own { int *WEAVEC_OWNED cells; };
int db_read(const struct db *db, int key);
int db_next(struct db *db);
int ref_read(const struct ref *r);
int ref_next(struct ref *r);
int ref_keep(struct ref *WEAVEC_PRESERVES r);
int cb_run(struct cb *c);
int own_run(struct own *o);
int *own_cell(struct own *o);
void *own_any(struct own *o);
struct map { void **WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) slots; size_t cap; };
void *map_get(const struct map *m, int key);
void *map_put(struct map *m, int key, void *WEAVEC_ESCAPES value);
void *WEAVEC_OWNED map_take(struct map *m, int key);
struct node *WEAVEC_OWNED take(struct graph *g, int key);
struct g2 { struct weavec_arena arena; struct map map; };
