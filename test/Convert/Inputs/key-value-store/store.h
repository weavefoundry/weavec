#ifndef STORE_H
#define STORE_H
#include <stdbool.h>
#include <stddef.h>
#include "buf.h"

struct store;

typedef bool (*store_visit)(const char *key, const char *value, void *ctx);

struct store *store_open(void);
void store_close(struct store *s);
int store_put(struct store *s, const char *key, const char *value);
const char *store_get(const struct store *s, const char *key);
bool store_del(struct store *s, const char *key);
size_t store_count(const struct store *s);
void store_each(const struct store *s, store_visit visit, void *ctx);
int store_dump(const struct store *s, struct buf *out);

/* Transactions: undo what happened since store_begin. */
int store_begin(struct store *s);
void store_commit(struct store *s);
void store_rollback(struct store *s);

#endif
