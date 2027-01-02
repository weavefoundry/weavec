// A spell checker: a tree of words by their distance, and lists of suggestions.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct word {
  char *text;
  int count;
  struct word *child; // the first child
  struct word *sibling;
  int distance; // from the parent
};

struct dict {
  struct word *root;
  size_t words;
};

struct match {
  const struct word *word;
  int distance;
};

struct matches {
  struct match *items;
  size_t len, cap;
};

static int min3(int a, int b, int c) {
  int m = a < b ? a : b;
  return m < c ? m : c;
}

static int edit_distance(const char *a, const char *b) {
  size_t n = strlen(a), m = strlen(b);
  int *row = malloc((m + 1) * sizeof *row);
  if (!row)
    abort();
  for (size_t j = 0; j <= m; j++)
    row[j] = (int)j;
  for (size_t i = 1; i <= n; i++) {
    int corner = row[0];
    row[0] = (int)i;
    for (size_t j = 1; j <= m; j++) {
      int up = row[j];
      row[j] = min3(up + 1, row[j - 1] + 1, corner + (a[i - 1] != b[j - 1]));
      corner = up;
    }
  }
  int result = row[m];
  free(row);
  return result;
}

static struct word *word_new(const char *text, int distance) {
  struct word *w = calloc(1, sizeof *w);
  if (!w)
    abort();
  w->text = strdup(text);
  if (!w->text)
    abort();
  w->count = 1;
  w->distance = distance;
  return w;
}

static void word_free(struct word *w) {
  while (w) {
    struct word *next = w->sibling;
    word_free(w->child);
    free(w->text);
    free(w);
    w = next;
  }
}

static bool dict_add(struct dict *d, const char *text) {
  if (!d->root) {
    d->root = word_new(text, 0);
    d->words++;
    return true;
  }
  struct word *at = d->root;
  for (;;) {
    int distance = edit_distance(at->text, text);
    if (distance == 0) {
      at->count++;
      return false;
    }
    struct word *child = at->child;
    while (child && child->distance != distance)
      child = child->sibling;
    if (!child) {
      struct word *w = word_new(text, distance);
      w->sibling = at->child;
      at->child = w;
      d->words++;
      return true;
    }
    at = child;
  }
}

static void matches_add(struct matches *m, const struct word *w, int distance) {
  if (m->len == m->cap) {
    size_t cap = m->cap ? m->cap * 2 : 4;
    struct match *items = realloc(m->items, cap * sizeof *items);
    if (!items)
      abort();
    m->items = items;
    m->cap = cap;
  }
  m->items[m->len].word = w;
  m->items[m->len].distance = distance;
  m->len++;
}

static void search(const struct word *w, const char *text, int radius,
                   struct matches *out) {
  int distance = edit_distance(w->text, text);
  if (distance <= radius)
    matches_add(out, w, distance);
  for (const struct word *c = w->child; c; c = c->sibling)
    if (c->distance >= distance - radius && c->distance <= distance + radius)
      search(c, text, radius, out);
}

static int by_quality(const void *a, const void *b) {
  const struct match *x = a, *y = b;
  if (x->distance != y->distance)
    return x->distance - y->distance;
  if (x->word->count != y->word->count)
    return y->word->count - x->word->count;
  return strcmp(x->word->text, y->word->text);
}

static bool dict_has(const struct dict *d, const char *text) {
  const struct word *at = d->root;
  while (at) {
    int distance = edit_distance(at->text, text);
    if (distance == 0)
      return true;
    const struct word *child = at->child;
    while (child && child->distance != distance)
      child = child->sibling;
    at = child;
  }
  return false;
}

// The next word of `*text`, in lower case; the caller frees it.
static char *next_word(const char **text) {
  const char *p = *text;
  while (*p && !isalpha((unsigned char)*p))
    p++;
  if (!*p) {
    *text = p;
    return NULL;
  }
  const char *start = p;
  while (isalpha((unsigned char)*p) || *p == '\'')
    p++;
  size_t len = (size_t)(p - start);
  char *word = malloc(len + 1);
  if (!word)
    abort();
  for (size_t i = 0; i < len; i++)
    word[i] = (char)tolower((unsigned char)start[i]);
  word[len] = '\0';
  *text = p;
  return word;
}

static void learn(struct dict *d, const char *text) {
  char *word;
  while ((word = next_word(&text)) != NULL) {
    dict_add(d, word);
    free(word);
  }
}

static int check(const struct dict *d, const char *text) {
  int wrong = 0;
  char *word;
  while ((word = next_word(&text)) != NULL) {
    if (!dict_has(d, word)) {
      struct matches found = {0};
      search(d->root, word, 2, &found);
      if (found.len)
        qsort(found.items, found.len, sizeof *found.items, by_quality);
      printf("%s:", word);
      for (size_t i = 0; i < found.len && i < 3; i++)
        printf(" %s(%d)", found.items[i].word->text, found.items[i].distance);
      printf("%s\n", found.len ? "" : " ?");
      free(found.items);
      wrong++;
    }
    free(word);
  }
  return wrong;
}

int main(void) {
  struct dict d = {0};
  learn(&d, "The quick brown fox jumps over the lazy dog. The dog sleeps, and "
            "the fox runs through the quiet forest to find its breakfast.");
  learn(&d, "A dog and a fox are not friends; they're quite different.");
  printf("%zu words\n", d.words);
  int wrong = check(&d, "The quik brwn fox jmps ovr teh lazzy dog, qiute "
                        "diferent xylophone");
  printf("%d wrong\n", wrong);
  word_free(d.root);
  return 0;
}
