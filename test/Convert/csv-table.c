// A table of rows of cells read from CSV.
// RUN: %convert %s
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char **cells;
  int n_cells;
} Row;

typedef struct {
  Row *rows;
  int n_rows;
} Table;

static char *copy_range(const char *begin, const char *end) {
  size_t n = (size_t)(end - begin);
  char *s = malloc(n + 1);
  if (s) {
    memcpy(s, begin, n);
    s[n] = 0;
  }
  return s;
}

static int row_add(Row *row, char *cell) {
  char **cells = realloc(row->cells, sizeof(char *) * (size_t)(row->n_cells + 1));
  if (!cells)
    return -1;
  cells[row->n_cells++] = cell;
  row->cells = cells;
  return 0;
}

static void row_clear(Row *row) {
  for (int i = 0; i < row->n_cells; i++)
    free(row->cells[i]);
  free(row->cells);
  row->cells = NULL;
  row->n_cells = 0;
}

static int parse_row(Row *row, const char *line) {
  const char *p = line;
  for (;;) {
    const char *end = p + strcspn(p, ",\n");
    char *cell = copy_range(p, end);
    if (!cell || row_add(row, cell) != 0) {
      free(cell);
      row_clear(row);
      return -1;
    }
    if (*end != ',')
      return 0;
    p = end + 1;
  }
}

static void table_free(Table *t) {
  if (!t)
    return;
  for (int i = 0; i < t->n_rows; i++)
    row_clear(&t->rows[i]);
  free(t->rows);
  free(t);
}

static Table *table_read(FILE *in) {
  Table *t = calloc(1, sizeof *t);
  if (!t)
    return NULL;
  char *line = NULL;
  size_t size = 0;
  while (getline(&line, &size, in) > 0) {
    Row row = {NULL, 0};
    if (parse_row(&row, line) != 0)
      goto error;
    Row *rows = realloc(t->rows, sizeof(Row) * (size_t)(t->n_rows + 1));
    if (!rows) {
      row_clear(&row);
      goto error;
    }
    t->rows = rows;
    t->rows[t->n_rows++] = row;
  }
  free(line);
  return t;
error:
  free(line);
  table_free(t);
  return NULL;
}

int main(void) {
  const char *path = "csv.tmp";
  FILE *f = fopen(path, "w");
  if (!f) {
    fprintf(stderr, "%s: %s\n", path, strerror(errno));
    return 1;
  }
  fputs("name,qty,price\napple,3,1.25\npear,10,0.5\n", f);
  fclose(f);
  f = fopen(path, "r");
  if (!f)
    return 1;
  Table *t = table_read(f);
  fclose(f);
  remove(path);
  if (!t)
    return 1;
  double total = 0;
  for (int i = 1; i < t->n_rows; i++) {
    const Row *r = &t->rows[i];
    if (r->n_cells == 3)
      total += atoi(r->cells[1]) * strtod(r->cells[2], NULL);
  }
  printf("%d rows, total %.2f\n", t->n_rows, total);
  table_free(t);
  return 0;
}
