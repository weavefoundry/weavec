// A tree of words by their edit distance.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Child Child;
typedef struct Word {
  char *text;
  int count;
  Child *children;
} Word;
struct Child {
  int distance;
  Word *word;
  Child *next;
};
typedef struct {
  const Word **items;
  size_t count, capacity;
} Hits;

static void *check(void *block) {
  if (!block) {
    perror("bktree");
    exit(1);
  }
  return block;
}

static int distance(const char *a, const char *b) {
  size_t n = strlen(b);
  int *row = check(malloc((n + 1) * sizeof *row));
  for (size_t j = 0; j <= n; j++)
    row[j] = (int)j;
  for (size_t i = 1; a[i - 1]; i++) {
    int corner = row[0];
    row[0] = (int)i;
    for (size_t j = 1; j <= n; j++) {
      int above = row[j];
      int best = corner + (a[i - 1] != b[j - 1]);
      if (above + 1 < best)
        best = above + 1;
      if (row[j - 1] + 1 < best)
        best = row[j - 1] + 1;
      corner = above;
      row[j] = best;
    }
  }
  int result = row[n];
  free(row);
  return result;
}

static Word *new_word(const char *text) {
  Word *word = check(calloc(1, sizeof *word));
  word->text = check(strdup(text));
  word->count = 1;
  return word;
}

static void add(Word **root, const char *text) {
  Word **at = root;
  while (*at) {
    int d = distance((*at)->text, text);
    if (d == 0) {
      (*at)->count++;
      return;
    }
    Child *child = (*at)->children;
    while (child && child->distance != d)
      child = child->next;
    if (!child) {
      child = check(malloc(sizeof *child));
      child->distance = d;
      child->word = NULL;
      child->next = (*at)->children;
      (*at)->children = child;
    }
    at = &child->word;
  }
  *at = new_word(text);
}

static void search(const Word *word, const char *text, int limit, Hits *hits) {
  if (!word)
    return;
  int d = distance(word->text, text);
  if (d <= limit) {
    if (hits->count == hits->capacity) {
      size_t capacity = hits->capacity ? hits->capacity * 2 : 4;
      hits->items = check(realloc(hits->items, capacity * sizeof *hits->items));
      hits->capacity = capacity;
    }
    hits->items[hits->count++] = word;
  }
  for (const Child *child = word->children; child; child = child->next)
    if (child->distance >= d - limit && child->distance <= d + limit)
      search(child->word, text, limit, hits);
}

static void free_words(Word *word) {
  if (!word)
    return;
  Child *child = word->children;
  while (child) {
    Child *next = child->next;
    free_words(child->word);
    free(child);
    child = next;
  }
  free(word->text);
  free(word);
}

static int depth(const Word *word) {
  int best = 0;
  if (!word)
    return 0;
  for (const Child *child = word->children; child; child = child->next) {
    int d = depth(child->word);
    if (d > best)
      best = d;
  }
  return best + 1;
}

static int by_text(const void *a, const void *b) {
  const Word *const *left = a, *const *right = b;
  return strcmp((*left)->text, (*right)->text);
}

int main(void) {
  static const char text[] =
      "the quick brown fox jumps over the lazy dog while the slow green turtle "
      "watches the brown bear and the other fox; a boat floats by, the goat "
      "coats the moat with oats, and the bold cat boasts of the coast";
  Word *root = NULL;
  char buffer[32];
  size_t n = 0;
  for (const char *p = text;; p++) {
    if (isalpha((unsigned char)*p) && n + 1 < sizeof buffer) {
      buffer[n++] = *p;
      continue;
    }
    buffer[n] = '\0';
    if (n > 0)
      add(&root, buffer);
    n = 0;
    if (!*p)
      break;
  }
  printf("depth %d\n", depth(root));
  static const char *const queries[] = {"goat", "te", "fix", "zzzzz"};
  for (size_t i = 0; i < sizeof queries / sizeof *queries; i++) {
    Hits hits = {0};
    search(root, queries[i], 1 + (int)(i % 2), &hits);
    if (hits.count > 1)
      qsort(hits.items, hits.count, sizeof *hits.items, by_text);
    printf("%s:", queries[i]);
    for (size_t j = 0; j < hits.count; j++)
      printf(" %s(%d)", hits.items[j]->text, hits.items[j]->count);
    printf("\n");
    free(hits.items);
  }
  free_words(root);
  return 0;
}
