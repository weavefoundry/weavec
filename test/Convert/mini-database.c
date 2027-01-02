// A database whose cells are numbers or texts, with rows, sorted indexes, a
// where clause that is parsed into a tree, and joins.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { T_INT, T_TEXT } coltype;
typedef struct cell {
  coltype type;
  union {
    long num;
    char *text;
  } as;
} cell;
typedef struct column {
  char name[16];
  coltype type;
} column;
typedef struct row {
  cell *cells;
  bool deleted;
} row;
typedef struct index {
  int column;
  size_t *order;
  size_t n, cap;
} index_t_;
typedef struct table {
  char *name;
  column *columns;
  int n_columns;
  row *rows;
  size_t n_rows, cap_rows;
  index_t_ *indexes;
  int n_indexes;
} table;
typedef struct expr {
  enum { E_CMP, E_AND, E_OR, E_NOT } op;
  int column;
  char cmp;
  cell value;
  struct expr *left, *right;
} expr;
struct parser {
  const table *t;
  const char *at;
  const char *error;
};

static void oom(void) {
  fprintf(stderr, "out of memory\n");
  exit(1);
}
static char *dup_n(const char *s, size_t n) {
  char *p = malloc(n + 1);
  if (!p)
    oom();
  memcpy(p, s, n);
  p[n] = '\0';
  return p;
}
static void cell_clear(cell *c) {
  if (c->type == T_TEXT)
    free(c->as.text);
  c->type = T_INT;
  c->as.num = 0;
}
static cell cell_copy(const cell *c) {
  cell to = {.type = c->type};
  if (c->type == T_TEXT)
    to.as.text = dup_n(c->as.text, strlen(c->as.text));
  else
    to.as.num = c->as.num;
  return to;
}
static int cell_compare(const cell *a, const cell *b) {
  if (a->type != b->type)
    return a->type < b->type ? -1 : 1;
  if (a->type == T_TEXT)
    return strcmp(a->as.text, b->as.text);
  return (a->as.num > b->as.num) - (a->as.num < b->as.num);
}
static cell parse_cell(coltype type, const char *s, size_t n) {
  cell c = {.type = type};
  if (type == T_TEXT) {
    c.as.text = dup_n(s, n);
  } else {
    char *copy = dup_n(s, n);
    c.as.num = strtol(copy, NULL, 10);
    free(copy);
  }
  return c;
}

static table *table_new(const char *name, const char *spec) {
  table *t = calloc(1, sizeof *t);
  if (!t)
    oom();
  t->name = dup_n(name, strlen(name));
  while (*spec) {
    size_t n = strcspn(spec, " ");
    t->columns =
        realloc(t->columns, (size_t)(t->n_columns + 1) * sizeof *t->columns);
    if (!t->columns)
      oom();
    column *c = &t->columns[t->n_columns++];
    c->type = spec[0] == '#' ? T_INT : T_TEXT;
    size_t skip = spec[0] == '#';
    snprintf(c->name, sizeof c->name, "%.*s", (int)(n - skip), spec + skip);
    spec += n;
    spec += strspn(spec, " ");
  }
  return t;
}
static int column_of(const table *t, const char *name, size_t n) {
  for (int i = 0; i < t->n_columns; i++)
    if (strlen(t->columns[i].name) == n &&
        memcmp(t->columns[i].name, name, n) == 0)
      return i;
  return -1;
}
static size_t index_lower(const table *t, const index_t_ *ix, const cell *key) {
  size_t lo = 0, hi = ix->n;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (cell_compare(&t->rows[ix->order[mid]].cells[ix->column], key) < 0)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo;
}
static void index_insert(const table *t, index_t_ *ix, size_t at_row) {
  if (ix->n == ix->cap) {
    ix->cap = ix->cap ? 2 * ix->cap : 8;
    ix->order = realloc(ix->order, ix->cap * sizeof *ix->order);
    if (!ix->order)
      oom();
  }
  size_t at = index_lower(t, ix, &t->rows[at_row].cells[ix->column]);
  memmove(ix->order + at + 1, ix->order + at, (ix->n - at) * sizeof *ix->order);
  ix->order[at] = at_row;
  ix->n++;
}
static void table_index(table *t, const char *column) {
  int c = column_of(t, column, strlen(column));
  if (c < 0)
    return;
  t->indexes =
      realloc(t->indexes, (size_t)(t->n_indexes + 1) * sizeof *t->indexes);
  if (!t->indexes)
    oom();
  index_t_ *ix = &t->indexes[t->n_indexes++];
  *ix = (index_t_){.column = c};
  for (size_t i = 0; i < t->n_rows; i++)
    if (!t->rows[i].deleted)
      index_insert(t, ix, i);
}
static void table_insert(table *t, const char *line) {
  if (t->n_rows == t->cap_rows) {
    size_t cap = t->cap_rows ? t->cap_rows * 2 : 4;
    row *rows = realloc(t->rows, cap * sizeof *rows);
    if (!rows)
      oom();
    t->rows = rows;
    t->cap_rows = cap;
  }
  row *r = &t->rows[t->n_rows];
  r->deleted = false;
  r->cells = calloc((size_t)t->n_columns, sizeof *r->cells);
  if (!r->cells)
    oom();
  for (int i = 0; i < t->n_columns; i++) {
    size_t n = strcspn(line, ",");
    r->cells[i] = parse_cell(t->columns[i].type, line, n);
    line += n;
    line += *line == ',';
  }
  t->n_rows++;
  for (int i = 0; i < t->n_indexes; i++)
    index_insert(t, &t->indexes[i], t->n_rows - 1);
}
static void table_free(table *t) {
  if (!t)
    return;
  for (size_t i = 0; i < t->n_rows; i++) {
    for (int c = 0; c < t->n_columns; c++)
      cell_clear(&t->rows[i].cells[c]);
    free(t->rows[i].cells);
  }
  for (int i = 0; i < t->n_indexes; i++)
    free(t->indexes[i].order);
  free(t->indexes);
  free(t->rows);
  free(t->columns);
  free(t->name);
  free(t);
}

static void expr_free(expr *e) {
  if (!e)
    return;
  expr_free(e->left);
  expr_free(e->right);
  cell_clear(&e->value);
  free(e);
}
static expr *expr_new(int op, expr *left, expr *right) {
  expr *e = calloc(1, sizeof *e);
  if (!e)
    oom();
  e->op = op;
  e->left = left;
  e->right = right;
  return e;
}
static void skip(struct parser *p) {
  while (*p->at == ' ')
    p->at++;
}
static bool word(struct parser *p, const char *w) {
  skip(p);
  size_t n = strlen(w);
  if (strncmp(p->at, w, n) != 0 || isalnum((unsigned char)p->at[n]))
    return false;
  p->at += n;
  return true;
}
static expr *parse_or(struct parser *p);
static expr *parse_term(struct parser *p) {
  if (word(p, "not")) {
    expr *e = parse_term(p);
    return e ? expr_new(E_NOT, e, NULL) : NULL;
  }
  skip(p);
  if (*p->at == '(') {
    p->at++;
    expr *e = parse_or(p);
    skip(p);
    if (e && *p->at != ')') {
      p->error = "expected )";
      expr_free(e);
      return NULL;
    }
    p->at += e != NULL;
    return e;
  }
  size_t n = strcspn(p->at, " <>=()");
  int c = column_of(p->t, p->at, n);
  if (c < 0) {
    p->error = "no such column";
    return NULL;
  }
  p->at += n;
  skip(p);
  if (!*p->at || !strchr("<>=", *p->at)) {
    p->error = "expected a comparison";
    return NULL;
  }
  expr *e = expr_new(E_CMP, NULL, NULL);
  e->column = c;
  e->cmp = *p->at++;
  skip(p);
  n = strcspn(p->at, " )");
  e->value = parse_cell(p->t->columns[c].type, p->at, n);
  p->at += n;
  return e;
}
static expr *parse_and(struct parser *p) {
  expr *e = parse_term(p);
  while (e && word(p, "and")) {
    expr *right = parse_term(p);
    if (!right) {
      expr_free(e);
      return NULL;
    }
    e = expr_new(E_AND, e, right);
  }
  return e;
}
static expr *parse_or(struct parser *p) {
  expr *e = parse_and(p);
  while (e && word(p, "or")) {
    expr *right = parse_and(p);
    if (!right) {
      expr_free(e);
      return NULL;
    }
    e = expr_new(E_OR, e, right);
  }
  return e;
}
static bool holds(const expr *e, const row *r) {
  switch (e->op) {
  case E_AND:
    return holds(e->left, r) && holds(e->right, r);
  case E_OR:
    return holds(e->left, r) || holds(e->right, r);
  case E_NOT:
    return !holds(e->left, r);
  case E_CMP: {
    int c = cell_compare(&r->cells[e->column], &e->value);
    return e->cmp == '<' ? c < 0 : e->cmp == '>' ? c > 0 : c == 0;
  }
  }
  return false;
}
static void print_row(const row *r, int n) {
  for (int i = 0; i < n; i++) {
    if (i)
      putchar('|');
    if (r->cells[i].type == T_TEXT)
      fputs(r->cells[i].as.text, stdout);
    else
      printf("%ld", r->cells[i].as.num);
  }
}
static int query(table *t, const char *where, bool remove) {
  struct parser p = {.t = t, .at = where};
  expr *e = parse_or(&p);
  skip(&p);
  if (!e || *p.at) {
    printf("error: %s at '%s'\n", p.error ? p.error : "junk", p.at);
    expr_free(e);
    return -1;
  }
  int n = 0;
  for (size_t i = 0; i < t->n_rows; i++) {
    row *r = &t->rows[i];
    if (r->deleted || !holds(e, r))
      continue;
    n++;
    if (remove) {
      r->deleted = true;
    } else {
      print_row(r, t->n_columns);
      putchar('\n');
    }
  }
  expr_free(e);
  return n;
}
static void join(const table *a, const char *on, const table *b,
                 const char *to) {
  int ca = column_of(a, on, strlen(on));
  const index_t_ *ix = NULL;
  for (int i = 0; i < b->n_indexes; i++)
    if (strcmp(b->columns[b->indexes[i].column].name, to) == 0)
      ix = &b->indexes[i];
  if (ca < 0 || !ix)
    return;
  for (size_t i = 0; i < a->n_rows; i++) {
    if (a->rows[i].deleted)
      continue;
    cell key = cell_copy(&a->rows[i].cells[ca]);
    for (size_t k = index_lower(b, ix, &key); k < ix->n; k++) {
      const row *other = &b->rows[ix->order[k]];
      if (cell_compare(&other->cells[ix->column], &key) != 0)
        break;
      if (other->deleted)
        continue;
      print_row(&a->rows[i], a->n_columns);
      printf(" -- ");
      print_row(other, b->n_columns);
      putchar('\n');
    }
    cell_clear(&key);
  }
}

int main(void) {
  table *people = table_new("people", "#id name #age"),
        *pets = table_new("pets", "#owner kind");
  static const char *const rows[] = {"1,ann,34", "2,bob,27", "3,cyd,61",
                                     "4,dee,19", "5,eve,45"};
  for (size_t i = 0; i < 5; i++)
    table_insert(people, rows[i]);
  table_index(pets, "owner");
  static const char *const animals[] = {"3,cat", "1,dog", "3,parrot", "5,newt",
                                        "1,cat"};
  for (size_t i = 0; i < 5; i++)
    table_insert(pets, animals[i]);
  printf("%d rows\n",
         query(people, "age > 30 and not (name = eve or id < 2)", false));
  printf("%d rows\n", query(people, "size > 3", false));
  printf("%d rows\n", query(people, "(age > 3", false));
  printf("%d removed\n", query(people, "age < 20 or name = ann", true));
  printf("%d removed\n", query(pets, "kind = parrot", true));
  join(people, "id", pets, "owner");
  table_free(people);
  table_free(pets);
  return 0;
}
