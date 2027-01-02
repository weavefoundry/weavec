// Tables read from text, joined, grouped and sorted, as in a report script.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char **cells;
  int n;
} record;
typedef struct {
  char **names;
  int columns;
  record *rows;
  int n, cap;
} table;

static void oom(void) {
  fprintf(stderr, "out of memory\n");
  exit(2);
}
static char **split(const char *line, char by, int *n) {
  int count = 1;
  for (const char *s = line; *s; s++)
    count += *s == by;
  char **cells = calloc((size_t)count, sizeof *cells);
  if (!cells)
    oom();
  for (int i = 0; i < count; i++) {
    const char *end = strchr(line, by);
    size_t size = end ? (size_t)(end - line) : strlen(line);
    cells[i] = strndup(line, size);
    if (!cells[i])
      oom();
    line += size + (end != NULL);
  }
  *n = count;
  return cells;
}
static void drop_cells(char **cells, int n) {
  for (int i = 0; i < n; i++)
    free(cells[i]);
  free(cells);
}
static void append(table *t, record r) {
  if (t->n == t->cap) {
    t->cap = t->cap ? t->cap * 2 : 4;
    record *rows = realloc(t->rows, (size_t)t->cap * sizeof *rows);
    if (!rows)
      oom();
    t->rows = rows;
  }
  t->rows[t->n++] = r;
}
static table *parse(const char *text) {
  char *copy = strdup(text);
  table *t = calloc(1, sizeof *t);
  if (!copy || !t)
    oom();
  char *save = NULL;
  for (char *line = strtok_r(copy, "\n", &save); line;
       line = strtok_r(NULL, "\n", &save)) {
    record r;
    r.cells = split(line, ',', &r.n);
    if (!t->names) {
      t->names = r.cells;
      t->columns = r.n;
    } else if (r.n == t->columns) {
      append(t, r);
    } else {
      printf("skipped: %s\n", line);
      drop_cells(r.cells, r.n);
    }
  }
  free(copy);
  return t;
}
static void table_free(table *t) {
  for (int i = 0; i < t->n; i++)
    drop_cells(t->rows[i].cells, t->rows[i].n);
  free(t->rows);
  drop_cells(t->names, t->columns);
  free(t);
}
static int column(const table *t, const char *name) {
  for (int i = 0; i < t->columns; i++)
    if (strcmp(t->names[i], name) == 0)
      return i;
  return -1;
}
static char **merged(char **a, int n, char **b, int m, int skip) {
  char **cells = calloc((size_t)(n + m), sizeof *cells);
  if (!cells)
    oom();
  int at = 0;
  for (int i = 0; i < n; i++)
    cells[at++] = strdup(a[i]);
  for (int i = 0; i < m; i++)
    if (i != skip)
      cells[at++] = strdup(b[i]);
  return cells;
}
static table *join(const table *a, const table *b, const char *on) {
  int i = column(a, on), j = column(b, on);
  if (i < 0 || j < 0)
    return NULL;
  table *t = calloc(1, sizeof *t);
  if (!t)
    oom();
  t->columns = a->columns + b->columns - 1;
  t->names = merged(a->names, a->columns, b->names, b->columns, j);
  for (int x = 0; x < a->n; x++)
    for (int y = 0; y < b->n; y++)
      if (!strcmp(a->rows[x].cells[i], b->rows[y].cells[j]))
        append(t, (record){merged(a->rows[x].cells, a->columns,
                                  b->rows[y].cells, b->columns, j),
                           t->columns});
  return t;
}
static int sort_by;
static int compare(const void *x, const void *y) {
  const record *a = x, *b = y;
  return strcmp(a->cells[sort_by], b->cells[sort_by]);
}
static void sort(table *t, const char *by) {
  sort_by = column(t, by);
  if (sort_by >= 0)
    qsort(t->rows, (size_t)t->n, sizeof *t->rows, compare);
}
static int keep(table *t, const char *name, const char *value) {
  int c = column(t, name), n = 0;
  if (c < 0)
    return 0;
  for (int i = 0; i < t->n; i++) {
    if (strcmp(t->rows[i].cells[c], value) == 0)
      t->rows[n++] = t->rows[i];
    else
      drop_cells(t->rows[i].cells, t->rows[i].n);
  }
  int gone = t->n - n;
  t->n = n;
  return gone;
}
static void print(const table *t) {
  for (int c = 0; c < t->columns; c++)
    printf("%s%s", t->names[c], c + 1 < t->columns ? " | " : "\n");
  for (int i = 0; i < t->n; i++)
    for (int c = 0; c < t->columns; c++)
      printf("%s%s", t->rows[i].cells[c], c + 1 < t->columns ? " | " : "\n");
}
static void groups(table *t, const char *by, const char *sum) {
  sort(t, by);
  int c = column(t, by), v = column(t, sum);
  for (int i = 0; i < t->n;) {
    const char *key = t->rows[i].cells[c];
    long total = 0;
    int n = 0;
    for (; i < t->n && !strcmp(t->rows[i].cells[c], key); i++, n++)
      total += strtol(t->rows[i].cells[v], NULL, 10);
    printf("%s: %d rows, %ld\n", key, n, total);
  }
}
int main(void) {
  table *people = parse(
      "id,name,city\n1,Ann,Bern\n2,Bob,Basel\n3,Cid,Bern\n4,Dora\n5,Eve,Chur");
  table *orders = parse("order,id,cents\na1,1,250\na2,3,1000\na3,1,75\na4,9,"
                        "10\na5,2,300\na6,3,5");
  table *all = join(orders, people, "id");
  table *none = join(orders, people, "city");
  printf("%s\n", none ? "joined?" : "no column");
  if (!all)
    return 1;
  sort(all, "name");
  print(all);
  groups(all, "city", "cents");
  int gone = keep(all, "city", "Bern");
  printf("%d gone\n", gone);
  print(all);
  table_free(all);
  table_free(orders);
  table_free(people);
  return 0;
}
