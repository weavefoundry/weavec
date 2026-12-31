// A table store: columns with types, an index, cleanup by goto, and rows
// and keys that are made on the frame of what they borrow (RFC 0043
// amendment 285).
// RUN: %convert %s
/* A small in-memory table store with typed columns, indexes and goto cleanup.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum type { T_NULL, T_INT, T_TEXT };
struct value {
  enum type type;
  union {
    long i;
    char *s;
  } as;
};
struct column {
  char *name;
  enum type type;
};
struct row {
  struct value *cells;
  struct row *next_in_bucket;
};
struct index {
  int column;
  size_t nbuckets;
  struct row **buckets;
  struct index *next;
};
struct table {
  char *name;
  struct column *columns;
  int ncolumns;
  struct row **rows;
  size_t nrows, cap;
  struct index *indexes;
  struct table *next;
};
struct db {
  struct table *tables;
  char err[128];
};
static int db_error(struct db *db, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(db->err, sizeof db->err, fmt, ap);
  va_end(ap);
  return -1;
}
static void value_clear(struct value *v) {
  if (v->type == T_TEXT)
    free(v->as.s);
  v->type = T_NULL;
  v->as.i = 0;
}
static int value_copy(struct value *to, const struct value *from) {
  if (from->type == T_TEXT) {
    char *s = strdup(from->as.s);
    if (!s)
      return -1;
    to->type = T_TEXT;
    to->as.s = s;
  } else
    *to = *from;
  return 0;
}
static size_t value_hash(const struct value *v) {
  if (v->type == T_INT)
    return (size_t)v->as.i * 2654435761u;
  size_t h = 5381;
  if (v->type == T_TEXT)
    for (const char *p = v->as.s; *p; p++)
      h = h * 33 ^ (unsigned char)*p;
  return h;
}
static bool value_eq(const struct value *a, const struct value *b) {
  if (a->type != b->type)
    return false;
  switch (a->type) {
  case T_NULL:
    return false;
  case T_INT:
    return a->as.i == b->as.i;
  case T_TEXT:
    return strcmp(a->as.s, b->as.s) == 0;
  }
  return false;
}
static void row_free(struct row *r, int n) {
  if (!r)
    return;
  for (int i = 0; i < n; i++)
    value_clear(&r->cells[i]);
  free(r->cells);
  free(r);
}
static struct table *table_find(struct db *db, const char *name) {
  for (struct table *t = db->tables; t; t = t->next)
    if (!strcmp(t->name, name))
      return t;
  return NULL;
}
static int column_find(const struct table *t, const char *name) {
  for (int i = 0; i < t->ncolumns; i++)
    if (!strcmp(t->columns[i].name, name))
      return i;
  return -1;
}
static void index_free(struct index *ix) {
  free(ix->buckets);
  free(ix);
}
static void table_free(struct table *t) {
  while (t->indexes) {
    struct index *next = t->indexes->next;
    index_free(t->indexes);
    t->indexes = next;
  }
  for (size_t i = 0; i < t->nrows; i++)
    row_free(t->rows[i], t->ncolumns);
  free(t->rows);
  for (int i = 0; i < t->ncolumns; i++)
    free(t->columns[i].name);
  free(t->columns);
  free(t->name);
  free(t);
}
static int table_create(struct db *db, const char *name,
                        const struct column *columns, int n) {
  struct table *t = NULL;
  if (table_find(db, name))
    return db_error(db, "table %s exists", name);
  t = calloc(1, sizeof *t);
  if (!t)
    goto oom;
  t->name = strdup(name);
  t->columns = calloc((size_t)n, sizeof *t->columns);
  if (!t->name || !t->columns)
    goto oom;
  for (; t->ncolumns < n; t->ncolumns++) {
    struct column *c = &t->columns[t->ncolumns];
    c->type = columns[t->ncolumns].type;
    if (!(c->name = strdup(columns[t->ncolumns].name)))
      goto oom;
  }
  t->next = db->tables;
  db->tables = t;
  return 0;
oom:
  if (t)
    table_free(t);
  return db_error(db, "%s", strerror(ENOMEM));
}
static void index_add(struct index *ix, struct row *r) {
  struct row **b =
      &ix->buckets[value_hash(&r->cells[ix->column]) % ix->nbuckets];
  r->next_in_bucket = *b;
  *b = r;
}
static void index_remove(struct index *ix, struct row *r) {
  struct row **at =
      &ix->buckets[value_hash(&r->cells[ix->column]) % ix->nbuckets];
  while (*at && *at != r)
    at = &(*at)->next_in_bucket;
  if (*at)
    *at = r->next_in_bucket;
}
static int table_index(struct db *db, struct table *t, const char *column) {
  int c = column_find(t, column);
  if (c < 0)
    return db_error(db, "no column %s", column);
  if (t->indexes)
    return db_error(db, "%s has an index", t->name);
  struct index *ix = malloc(sizeof *ix);
  if (!ix)
    return db_error(db, "no memory");
  *ix = (struct index){
      .column = c, .nbuckets = 7, .buckets = calloc(7, sizeof *ix->buckets)};
  if (!ix->buckets) {
    free(ix);
    return db_error(db, "no memory");
  }
  for (size_t i = 0; i < t->nrows; i++)
    index_add(ix, t->rows[i]);
  ix->next = t->indexes;
  t->indexes = ix;
  return 0;
}
static int table_insert(struct db *db, struct table *t,
                        const struct value *cells) {
  struct row *r = calloc(1, sizeof *r);
  int rc = -1;
  if (!r || !(r->cells = calloc((size_t)t->ncolumns, sizeof *r->cells))) {
    db_error(db, "no memory");
    goto done;
  }
  for (int i = 0; i < t->ncolumns; i++) {
    if (cells[i].type != T_NULL && cells[i].type != t->columns[i].type) {
      db_error(db, "wrong type for %s.%s", t->name, t->columns[i].name);
      goto done;
    }
    if (value_copy(&r->cells[i], &cells[i]) < 0) {
      db_error(db, "no memory");
      goto done;
    }
  }
  if (t->nrows == t->cap) {
    size_t cap = t->cap ? t->cap * 2 : 4;
    struct row **rows = realloc(t->rows, cap * sizeof *rows);
    if (!rows) {
      db_error(db, "no memory");
      goto done;
    }
    t->rows = rows;
    t->cap = cap;
  }
  for (struct index *ix = t->indexes; ix; ix = ix->next)
    index_add(ix, r);
  t->rows[t->nrows++] = r;
  r = NULL;
  rc = 0;
done:
  if (r) {
    if (r->cells)
      row_free(r, t->ncolumns);
    else
      free(r);
  }
  return rc;
}
static const struct row *table_get(const struct table *t, int column,
                                   const struct value *key) {
  for (const struct index *ix = t->indexes; ix; ix = ix->next)
    if (ix->column == column) {
      for (const struct row *r = ix->buckets[value_hash(key) % ix->nbuckets]; r;
           r = r->next_in_bucket)
        if (value_eq(&r->cells[column], key))
          return r;
      return NULL;
    }
  for (size_t i = 0; i < t->nrows; i++)
    if (value_eq(&t->rows[i]->cells[column], key))
      return t->rows[i];
  return NULL;
}
static size_t table_delete(struct table *t, int column,
                           const struct value *key) {
  size_t kept = 0, gone = 0;
  for (size_t i = 0; i < t->nrows; i++) {
    struct row *r = t->rows[i];
    if (value_eq(&r->cells[column], key)) {
      for (struct index *ix = t->indexes; ix; ix = ix->next)
        index_remove(ix, r);
      row_free(r, t->ncolumns);
      gone++;
    } else
      t->rows[kept++] = r;
  }
  t->nrows = kept;
  return gone;
}
static int table_drop(struct db *db, const char *name) {
  for (struct table **at = &db->tables; *at; at = &(*at)->next)
    if (!strcmp((*at)->name, name)) {
      struct table *t = *at;
      *at = t->next;
      table_free(t);
      return 0;
    }
  return db_error(db, "no table %s", name);
}
static void row_print(const struct table *t, const struct row *r) {
  for (int i = 0; i < t->ncolumns; i++) {
    const struct value *v = &r->cells[i];
    printf("%s%s=", i ? ", " : "", t->columns[i].name);
    switch (v->type) {
    case T_NULL:
      printf("null");
      break;
    case T_INT:
      printf("%ld", v->as.i);
      break;
    case T_TEXT:
      printf("'%s'", v->as.s);
      break;
    }
  }
  putchar('\n');
}
static void db_close(struct db *db) {
  struct table *t = db->tables;
  while (t) {
    struct table *next = t->next;
    table_free(t);
    t = next;
  }
  db->tables = NULL;
}
int main(void) {
  struct db db = {0};
  struct column people[] = {{"id", T_INT}, {"name", T_TEXT}, {"age", T_INT}};
  struct column none[] = {{"x", T_INT}};
  if (table_create(&db, "people", people, 3) ||
      table_create(&db, "none", none, 1))
    return 1;
  if (table_create(&db, "people", people, 3))
    printf("error: %s\n", db.err);
  struct table *t = table_find(&db, "people");
  if (!t)
    return 1;
  static const struct {
    long id;
    const char *name;
    long age;
  } data[] = {{1, "ann", 30},
              {2, "bob", 41},
              {3, "cat", 30},
              {4, "dan", 19},
              {5, "eve", 30}};
  for (size_t i = 0; i < 5; i++) {
    char name[16];
    snprintf(name, sizeof name, "%s", data[i].name);
    struct value cells[3] = {{T_INT, {.i = data[i].id}},
                             {T_TEXT, {.s = name}},
                             {T_INT, {.i = data[i].age}}};
    if (i == 3)
      cells[2].type = T_NULL;
    if (table_insert(&db, t, cells))
      printf("error: %s\n", db.err);
    if (i == 1 && table_index(&db, t, "name"))
      printf("error: %s\n", db.err);
  }
  struct value wrong[3] = {
      {T_INT, {.i = 9}}, {T_INT, {.i = 9}}, {T_INT, {.i = 9}}};
  if (table_insert(&db, t, wrong))
    printf("error: %s\n", db.err);
  char key_text[] = "cat";
  struct value key = {T_TEXT, {.s = key_text}};
  const struct row *r = table_get(t, column_find(t, "name"), &key);
  if (r)
    row_print(t, r);
  struct value age = {T_INT, {.i = 30}};
  printf("deleted %zu\n", table_delete(t, 2, &age));
  printf("%s\n", table_get(t, 1, &key) ? "still there" : "gone");
  for (size_t i = 0; i < t->nrows; i++)
    row_print(t, t->rows[i]);
  if (table_drop(&db, "none") || table_drop(&db, "nothing"))
    printf("error: %s\n", db.err);
  db_close(&db);
  return 0;
}
