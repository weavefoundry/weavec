// A sparse matrix whose cells are in the list of their row, which owns
// them, and in the list of their column.
// RUN: %convert %s
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

/* A sparse matrix: each cell is in the list of its row and that of its
   column. */
struct cell {
  int row, col;
  double value;
  struct cell *right;
  struct cell *down;
};
struct matrix {
  int rows, cols;
  struct cell **row;
  struct cell **col;
  size_t cells;
};

static struct matrix *matrix_new(int rows, int cols) {
  if (rows <= 0 || cols <= 0)
    return NULL;
  struct matrix *m = calloc(1, sizeof *m);
  if (!m)
    return NULL;
  m->row = calloc((size_t)rows, sizeof *m->row);
  m->col = calloc((size_t)cols, sizeof *m->col);
  if (!m->row || !m->col) {
    free(m->row);
    free(m->col);
    free(m);
    return NULL;
  }
  m->rows = rows;
  m->cols = cols;
  return m;
}

static void matrix_free(struct matrix *m) {
  if (!m)
    return;
  for (int r = 0; r < m->rows; r++) {
    struct cell *c = m->row[r];
    while (c) {
      struct cell *next = c->right;
      free(c);
      c = next;
    }
  }
  free(m->row);
  free(m->col);
  free(m);
}

static double get(const struct matrix *m, int r, int c) {
  for (const struct cell *at = m->row[r]; at && at->col <= c; at = at->right)
    if (at->col == c)
      return at->value;
  return 0;
}

static bool set(struct matrix *m, int r, int c, double value) {
  if (r < 0 || r >= m->rows || c < 0 || c >= m->cols)
    return false;
  struct cell **across = &m->row[r];
  while (*across && (*across)->col < c)
    across = &(*across)->right;
  struct cell **down = &m->col[c];
  while (*down && (*down)->row < r)
    down = &(*down)->down;
  struct cell *found = *across;
  if (found && found->col == c) {
    if (value != 0) {
      found->value = value;
      return true;
    }
    *down = found->down;
    *across = found->right;
    free(found);
    m->cells--;
    return true;
  }
  if (value == 0)
    return true;
  struct cell *cell = malloc(sizeof *cell);
  if (!cell)
    return false;
  cell->row = r;
  cell->col = c;
  cell->value = value;
  cell->down = *down;
  *down = cell;
  cell->right = *across;
  *across = cell;
  m->cells++;
  return true;
}

static struct matrix *transpose(const struct matrix *m) {
  struct matrix *out = matrix_new(m->cols, m->rows);
  if (!out)
    return NULL;
  for (int r = 0; r < m->rows; r++)
    for (const struct cell *c = m->row[r]; c; c = c->right)
      if (!set(out, c->col, c->row, c->value)) {
        matrix_free(out);
        return NULL;
      }
  return out;
}

static struct matrix *multiply(const struct matrix *a, const struct matrix *b) {
  if (a->cols != b->rows)
    return NULL;
  struct matrix *out = matrix_new(a->rows, b->cols);
  if (!out)
    return NULL;
  for (int r = 0; r < a->rows; r++)
    for (int c = 0; c < b->cols; c++) {
      double sum = 0;
      const struct cell *x = a->row[r];
      const struct cell *y = b->col[c];
      while (x && y) {
        if (x->col < y->row) {
          x = x->right;
        } else if (x->col > y->row) {
          y = y->down;
        } else {
          sum += x->value * y->value;
          x = x->right;
          y = y->down;
        }
      }
      if (sum != 0 && !set(out, r, c, sum)) {
        matrix_free(out);
        return NULL;
      }
    }
  return out;
}

static void print(const struct matrix *m) {
  for (int r = 0; r < m->rows; r++) {
    for (int c = 0; c < m->cols; c++)
      printf("%4g", get(m, r, c));
    puts("");
  }
  printf("%zu cells\n", m->cells);
}

static double trace_down(const struct matrix *m, int c) {
  double sum = 0;
  for (const struct cell *at = m->col[c]; at; at = at->down)
    sum += at->value;
  return sum;
}

int main(void) {
  struct matrix *m = matrix_new(3, 4);
  if (!m)
    return 1;
  set(m, 0, 1, 2);
  set(m, 2, 1, 5);
  set(m, 1, 1, 3);
  set(m, 1, 3, 7);
  set(m, 0, 0, 1);
  set(m, 2, 2, -4);
  set(m, 9, 9, 1);
  print(m);
  printf("%g\n", trace_down(m, 1));
  struct matrix *t = transpose(m);
  struct matrix *p = t ? multiply(m, t) : NULL;
  if (p)
    print(p);
  set(m, 1, 1, 0);
  set(m, 0, 1, 0);
  set(m, 2, 2, 0);
  print(m);
  printf("%g\n", trace_down(m, 1));
  matrix_free(p);
  matrix_free(t);
  matrix_free(m);
  return 0;
}
