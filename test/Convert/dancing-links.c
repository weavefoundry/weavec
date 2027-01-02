// Exact cover by dancing links: rings of nodes in blocks that a table owns.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Node Node;
struct Node {
  Node *left, *right, *up, *down;
  Node *column;
  int row;
  int size;
};

typedef struct {
  Node *root;
  Node *columns;
  int column_count;
  Node **blocks;
  int block_count;
  int block_capacity;
  int *solution;
  int depth;
  int solutions;
  int limit;
  void (*found)(void *context, const int *rows, int count);
  void *context;
} Cover;

static Cover *cover_new(int columns, void (*found)(void *, const int *, int),
                        void *context) {
  Cover *c = calloc(1, sizeof *c);
  if (!c)
    return NULL;
  c->root = calloc(1, sizeof *c->root);
  c->columns = calloc((size_t)columns, sizeof *c->columns);
  c->solution = calloc((size_t)columns, sizeof *c->solution);
  if (!c->root || !c->columns || !c->solution) {
    free(c->root);
    free(c->columns);
    free(c->solution);
    free(c);
    return NULL;
  }
  c->column_count = columns;
  c->found = found;
  c->context = context;
  c->limit = 1000;
  c->root->left = c->root->right = c->root;
  for (int i = 0; i < columns; i++) {
    Node *n = &c->columns[i];
    n->up = n->down = n;
    n->column = n;
    n->right = c->root;
    n->left = c->root->left;
    c->root->left->right = n;
    c->root->left = n;
  }
  return c;
}

static bool cover_row(Cover *c, int row, const int *columns, int count) {
  Node *nodes = calloc((size_t)count, sizeof *nodes);
  if (!nodes)
    return false;
  if (c->block_count == c->block_capacity) {
    int capacity = c->block_capacity ? c->block_capacity * 2 : 8;
    Node **blocks = realloc(c->blocks, (size_t)capacity * sizeof *blocks);
    if (!blocks) {
      free(nodes);
      return false;
    }
    c->blocks = blocks;
    c->block_capacity = capacity;
  }
  c->blocks[c->block_count++] = nodes;
  for (int i = 0; i < count; i++) {
    Node *n = &nodes[i];
    Node *head = &c->columns[columns[i]];
    n->row = row;
    n->column = head;
    n->down = head;
    n->up = head->up;
    head->up->down = n;
    head->up = n;
    head->size++;
    n->left = &nodes[(i + count - 1) % count];
    n->right = &nodes[(i + 1) % count];
  }
  return true;
}

static void hide(Node *column) {
  column->right->left = column->left;
  column->left->right = column->right;
  for (Node *i = column->down; i != column; i = i->down)
    for (Node *j = i->right; j != i; j = j->right) {
      j->down->up = j->up;
      j->up->down = j->down;
      j->column->size--;
    }
}

static void unhide(Node *column) {
  for (Node *i = column->up; i != column; i = i->up)
    for (Node *j = i->left; j != i; j = j->left) {
      j->column->size++;
      j->down->up = j;
      j->up->down = j;
    }
  column->right->left = column;
  column->left->right = column;
}

static void search(Cover *c) {
  if (c->solutions == c->limit)
    return;
  if (c->root->right == c->root) {
    c->solutions++;
    if (c->found)
      c->found(c->context, c->solution, c->depth);
    return;
  }
  Node *best = c->root->right;
  for (Node *n = best->right; n != c->root; n = n->right)
    if (n->size < best->size)
      best = n;
  if (best->size == 0)
    return;
  hide(best);
  for (Node *r = best->down; r != best; r = r->down) {
    c->solution[c->depth++] = r->row;
    for (Node *j = r->right; j != r; j = j->right)
      hide(j->column);
    search(c);
    for (Node *j = r->left; j != r; j = j->left)
      unhide(j->column);
    c->depth--;
  }
  unhide(best);
}

static void cover_free(Cover *c) {
  if (!c)
    return;
  for (int i = 0; i < c->block_count; i++)
    free(c->blocks[i]);
  free(c->blocks);
  free(c->columns);
  free(c->root);
  free(c->solution);
  free(c);
}

struct sudoku {
  char cells[17];
  int count;
};

static void sudoku_found(void *context, const int *rows, int count) {
  struct sudoku *s = context;
  for (int i = 0; i < count; i++)
    s->cells[rows[i] / 4] = (char)('1' + rows[i] % 4);
  s->count++;
}

static void sudoku(const char *puzzle) {
  struct sudoku s = {0};
  Cover *c = cover_new(64, sudoku_found, &s);
  if (!c)
    return;
  for (int cell = 0; cell < 16; cell++)
    for (int digit = 0; digit < 4; digit++) {
      if (puzzle[cell] != '.' && puzzle[cell] != '1' + digit)
        continue;
      int row = cell / 4, column = cell % 4, box = row / 2 * 2 + column / 2;
      int columns[] = {cell, 16 + row * 4 + digit, 32 + column * 4 + digit,
                       48 + box * 4 + digit};
      if (!cover_row(c, cell * 4 + digit, columns, 4)) {
        cover_free(c);
        return;
      }
    }
  c->limit = 3;
  search(c);
  printf("%s -> %s (%d)\n", puzzle, s.count ? s.cells : "none", s.count);
  cover_free(c);
}

static void tilings(int width, int height) {
  Cover *c = cover_new(width * height, NULL, NULL);
  if (!c)
    return;
  int row = 0;
  for (int y = 0; y < height; y++)
    for (int x = 0; x < width; x++) {
      int across[] = {y * width + x, y * width + x + 1};
      int down[] = {y * width + x, (y + 1) * width + x};
      if (x + 1 < width)
        cover_row(c, row++, across, 2);
      if (y + 1 < height)
        cover_row(c, row++, down, 2);
    }
  search(c);
  printf("%dx%d: %d domino tilings\n", width, height, c->solutions);
  cover_free(c);
}

int main(void) {
  sudoku("1..4....2......3");
  sudoku("12344321........");
  sudoku("11..............");
  tilings(4, 4);
  tilings(2, 7);
  tilings(3, 3);
  tilings(5, 4);
}
