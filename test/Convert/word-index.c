// An AVL map from words to lists of lines: nodes that go down and come back
// up through recursive calls, and an iterator with a stack.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct lines {
  int *at;
  int count, capacity;
};

struct node {
  char *word;
  struct lines lines;
  struct node *left, *right;
  int height;
};

struct map {
  struct node *root;
  int size;
};

static int height(const struct node *n) { return n ? n->height : 0; }
static int max(int a, int b) { return a > b ? a : b; }
static void update(struct node *n) {
  n->height = 1 + max(height(n->left), height(n->right));
}

static struct node *rotate_right(struct node *y) {
  struct node *x = y->left;
  y->left = x->right;
  x->right = y;
  update(y);
  update(x);
  return x;
}

static struct node *rotate_left(struct node *x) {
  struct node *y = x->right;
  x->right = y->left;
  y->left = x;
  update(x);
  update(y);
  return y;
}

static struct node *balance(struct node *n) {
  update(n);
  int lean = height(n->left) - height(n->right);
  if (lean > 1) {
    if (height(n->left->left) < height(n->left->right))
      n->left = rotate_left(n->left);
    return rotate_right(n);
  }
  if (lean < -1) {
    if (height(n->right->right) < height(n->right->left))
      n->right = rotate_right(n->right);
    return rotate_left(n);
  }
  return n;
}

static bool lines_add(struct lines *l, int line) {
  if (l->count && l->at[l->count - 1] == line)
    return true;
  if (l->count == l->capacity) {
    int capacity = l->capacity ? l->capacity * 2 : 4;
    int *at = realloc(l->at, (size_t)capacity * sizeof *at);
    if (!at)
      return false;
    l->at = at;
    l->capacity = capacity;
  }
  l->at[l->count++] = line;
  return true;
}

static struct node *node_new(const char *word) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return NULL;
  n->word = strdup(word);
  if (!n->word) {
    free(n);
    return NULL;
  }
  n->height = 1;
  return n;
}

static void node_free(struct node *n) {
  if (!n)
    return;
  node_free(n->left);
  node_free(n->right);
  free(n->word);
  free(n->lines.at);
  free(n);
}

static struct node *insert(struct node *n, const char *word, int line,
                           bool *added) {
  if (!n) {
    n = node_new(word);
    if (n) {
      lines_add(&n->lines, line);
      *added = true;
    }
    return n;
  }
  int order = strcmp(word, n->word);
  if (order == 0) {
    lines_add(&n->lines, line);
    return n;
  }
  if (order < 0)
    n->left = insert(n->left, word, line, added);
  else
    n->right = insert(n->right, word, line, added);
  return balance(n);
}

static struct node *take_least(struct node *n, struct node **least) {
  if (!n->left) {
    struct node *right = n->right;
    n->right = NULL;
    *least = n;
    return right;
  }
  n->left = take_least(n->left, least);
  return balance(n);
}

static struct node *erase(struct node *n, const char *word, bool *erased) {
  if (!n)
    return NULL;
  int order = strcmp(word, n->word);
  if (order < 0) {
    n->left = erase(n->left, word, erased);
  } else if (order > 0) {
    n->right = erase(n->right, word, erased);
  } else {
    *erased = true;
    struct node *left = n->left, *right = n->right;
    n->left = n->right = NULL;
    node_free(n);
    if (!right)
      return left;
    struct node *least = NULL;
    right = take_least(right, &least);
    least->left = left;
    least->right = right;
    return balance(least);
  }
  return balance(n);
}

static void map_add(struct map *m, const char *word, int line) {
  bool added = false;
  m->root = insert(m->root, word, line, &added);
  m->size += added;
}

static bool map_erase(struct map *m, const char *word) {
  bool erased = false;
  m->root = erase(m->root, word, &erased);
  m->size -= erased;
  return erased;
}

static const struct node *map_find(const struct map *m, const char *word) {
  const struct node *n = m->root;
  while (n) {
    int order = strcmp(word, n->word);
    if (order == 0)
      return n;
    n = order < 0 ? n->left : n->right;
  }
  return NULL;
}

struct iterator {
  const struct node *stack[48];
  int depth;
};

static void push_left(struct iterator *it, const struct node *n) {
  for (; n && it->depth < 48; n = n->left)
    it->stack[it->depth++] = n;
}

static struct iterator map_begin(const struct map *m) {
  struct iterator it = {.depth = 0};
  push_left(&it, m->root);
  return it;
}

static const struct node *next(struct iterator *it) {
  if (it->depth == 0)
    return NULL;
  const struct node *n = it->stack[--it->depth];
  push_left(it, n->right);
  return n;
}

static struct map map_common(const struct map *a, const struct map *b) {
  struct map both = {0};
  struct iterator i = map_begin(a), j = map_begin(b);
  const struct node *x = next(&i), *y = next(&j);
  while (x && y) {
    int order = strcmp(x->word, y->word);
    if (order == 0) {
      for (int k = 0; k < x->lines.count; k++)
        map_add(&both, x->word, x->lines.at[k]);
      x = next(&i);
      y = next(&j);
    } else if (order < 0) {
      x = next(&i);
    } else {
      y = next(&j);
    }
  }
  return both;
}

static void map_clear(struct map *m) {
  node_free(m->root);
  m->root = NULL;
  m->size = 0;
}

static void map_print(const struct map *m) {
  struct iterator it = map_begin(m);
  for (const struct node *n = next(&it); n; n = next(&it)) {
    printf("%s:", n->word);
    for (int i = 0; i < n->lines.count; i++)
      printf(" %d", n->lines.at[i]);
    printf("\n");
  }
  printf("(%d words, height %d)\n", m->size, height(m->root));
}

static void index_text(struct map *m, const char *text) {
  char word[32];
  size_t length = 0;
  int line = 1;
  for (const char *p = text;; p++) {
    if (*p >= 'a' && *p <= 'z') {
      if (length + 1 < sizeof word)
        word[length++] = *p;
      continue;
    }
    if (length) {
      word[length] = '\0';
      map_add(m, word, line);
      length = 0;
    }
    if (*p == '\n')
      line++;
    if (*p == '\0')
      break;
  }
}

int main(void) {
  struct map a = {0}, b = {0};
  index_text(&a, "the quick brown fox\njumps over the lazy dog\nthe dog "
                 "sleeps\nand the fox runs");
  index_text(&b, "a dog and a fox\nmeet a cat\nthe cat runs");
  map_print(&a);
  struct map both = map_common(&a, &b);
  map_print(&both);
  const char *gone[] = {"the", "fox", "dog", "zebra", "and"};
  for (size_t i = 0; i < sizeof gone / sizeof *gone; i++)
    printf("%s %s\n", gone[i], map_erase(&a, gone[i]) ? "erased" : "not there");
  map_print(&a);
  const struct node *n = map_find(&a, "jumps");
  printf("%s\n", n ? n->word : "none");
  for (int i = 0; i < 200; i++) {
    char word[16];
    snprintf(word, sizeof word, "w%d", i * 37 % 200);
    map_add(&b, word, i);
  }
  printf("%d %d\n", b.size, height(b.root));
  for (int i = 0; i < 200; i += 2) {
    char word[16];
    snprintf(word, sizeof word, "w%d", i);
    map_erase(&b, word);
  }
  printf("%d\n", b.size);
  map_clear(&a);
  map_clear(&b);
  map_clear(&both);
  return 0;
}
