// An automaton that finds many words at once: a trie, its failure links,
// and what it says of a text.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FANOUT 26
typedef struct node {
  struct node *next[FANOUT];
  struct node *fail;
  struct node *dict;
  char *word;
  int id, depth;
} node;
typedef struct match {
  size_t at;
  const node *of;
  struct match *next;
} match;
typedef struct machine {
  node *root;
  int words, nodes;
  bool built;
} machine;
struct queue {
  node **items;
  size_t head, tail, cap;
};

static void *xalloc(size_t n, size_t size) {
  void *p = calloc(n, size);
  if (p == NULL) {
    perror("calloc");
    exit(EXIT_FAILURE);
  }
  return p;
}
static bool queue_empty(const struct queue *q) { return q->head == q->tail; }
static void enqueue(struct queue *q, node *n) {
  if (q->tail == q->cap) {
    size_t cap = q->cap ? q->cap * 2 : 8;
    node **items = realloc(q->items, cap * sizeof *items);
    if (!items)
      exit(EXIT_FAILURE);
    q->items = items;
    q->cap = cap;
  }
  q->items[q->tail++] = n;
}
static node *dequeue(struct queue *q) {
  return queue_empty(q) ? NULL : q->items[q->head++];
}

static int slot_of(char c) {
  return isalpha((unsigned char)c) ? tolower((unsigned char)c) - 'a' : -1;
}

static machine *machine_new(void) {
  machine *m = xalloc(1, sizeof *m);
  m->root = xalloc(1, sizeof *m->root);
  m->nodes = 1;
  return m;
}
static bool machine_add(machine *m, const char *word) {
  node *at = m->root;
  if (m->built || *word == '\0')
    return false;
  for (const char *p = word; *p; p++) {
    int i = slot_of(*p);
    if (i < 0)
      return false;
    if (!at->next[i]) {
      at->next[i] = xalloc(1, sizeof(node));
      at->next[i]->depth = at->depth + 1;
      m->nodes++;
    }
    at = at->next[i];
  }
  if (at->word)
    return false;
  at->word = strdup(word);
  at->id = m->words++;
  return at->word != NULL;
}
static void machine_build(machine *m) {
  struct queue q = {0};
  m->root->fail = m->root;
  for (int i = 0; i < FANOUT; i++)
    if (m->root->next[i]) {
      m->root->next[i]->fail = m->root;
      enqueue(&q, m->root->next[i]);
    }
  node *n;
  while ((n = dequeue(&q)) != NULL) {
    for (int i = 0; i < FANOUT; i++) {
      node *child = n->next[i];
      if (!child)
        continue;
      node *f = n->fail;
      while (f != m->root && !f->next[i])
        f = f->fail;
      child->fail = f->next[i] ? f->next[i] : m->root;
      child->dict = child->fail->word ? child->fail : child->fail->dict;
      enqueue(&q, child);
    }
  }
  free(q.items);
  m->built = true;
}
static match *machine_run(const machine *m, const char *text, int *count) {
  match *first = NULL, **tail = &first;
  const node *at = m->root;
  *count = 0;
  for (size_t i = 0; text[i]; i++) {
    int s = slot_of(text[i]);
    if (s < 0) {
      at = m->root;
      continue;
    }
    while (at != m->root && !at->next[s])
      at = at->fail;
    if (at->next[s])
      at = at->next[s];
    for (const node *hit = at->word ? at : at->dict; hit; hit = hit->dict) {
      match *found = xalloc(1, sizeof *found);
      found->at = i + 1 - (size_t)hit->depth;
      found->of = hit;
      *tail = found;
      tail = &found->next;
      ++*count;
    }
  }
  return first;
}
static void matches_free(match *m) {
  while (m) {
    match *next = m->next;
    free(m);
    m = next;
  }
}
/* Keeps the longest matches that do not overlap. */
static match *leftmost(match *all) {
  match **at = &all;
  size_t end = 0;
  while (*at) {
    match *m = *at, *best = m;
    for (match *k = m->next; k; k = k->next)
      if (k->at <= best->at &&
          k->at + (size_t)k->of->depth >= best->at + (size_t)best->of->depth)
        best = k;
    if (m != best || m->at < end) {
      *at = m->next;
      free(m);
      continue;
    }
    end = m->at + (size_t)m->of->depth;
    at = &m->next;
  }
  return all;
}
static char *mask(const char *text, const match *m) {
  char *out = strdup(text);
  if (!out)
    exit(EXIT_FAILURE);
  for (; m; m = m->next)
    for (int i = 1; i < m->of->depth; i++)
      out[m->at + (size_t)i] = '*';
  return out;
}
static void node_free(node *n) {
  if (!n)
    return;
  for (int i = 0; i < FANOUT; i++)
    node_free(n->next[i]);
  free(n->word);
  free(n);
}
static void machine_free(machine *m) {
  if (m) {
    node_free(m->root);
    free(m);
  }
}

int main(void) {
  static const char *const words[] = {"he",    "she", "his", "hers", "her",
                                      "usher", "he",  "s1",  ""};
  machine *m = machine_new();
  for (size_t i = 0; i < sizeof words / sizeof words[0]; i++)
    printf("%s%s", machine_add(m, words[i]) ? "+" : "-", words[i]);
  printf(" (%d words, %d nodes)\n", m->words, m->nodes);
  machine_build(m);
  static const char *const texts[] = {"Ushers said: he saw his heirs",
                                      "nothing", "sheshe"};
  for (size_t i = 0; i < 3; i++) {
    int n;
    match *found = machine_run(m, texts[i], &n);
    printf("%d:", n);
    for (const match *k = found; k; k = k->next)
      printf(" %s@%zu#%d", k->of->word, k->at, k->of->id);
    found = leftmost(found);
    char *masked = mask(texts[i], found);
    printf(" | %s\n", masked);
    free(masked);
    matches_free(found);
  }
  machine_free(m);
  return 0;
}
