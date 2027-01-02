// FIRST and FOLLOW sets of a grammar, its table, and a parse with it.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct symbol symbol;
typedef struct rule {
  symbol *left;
  symbol **right;
  int n;
  struct rule *next;
} rule;
struct symbol {
  char *name;
  bool terminal, nullable;
  bool *first, *follow;
  const rule **row;
  int id;
  struct symbol *next;
};
typedef struct {
  symbol *symbols;
  rule *rules;
  int count;
  symbol *end;
} grammar;

static void *zeroed(size_t n, size_t size) {
  void *p = calloc(n ? n : 1, size);
  if (!p) {
    fprintf(stderr, "no memory\n");
    exit(1);
  }
  return p;
}
static symbol *lookup(grammar *g, const char *name, size_t n) {
  symbol **at = &g->symbols;
  for (; *at; at = &(*at)->next)
    if (strlen((*at)->name) == n && !strncmp((*at)->name, name, n))
      return *at;
  symbol *s = zeroed(1, sizeof *s);
  s->name = strndup(name, n);
  s->terminal = true;
  s->id = g->count++;
  *at = s;
  return s;
}
static void add_rule(grammar *g, const char *text) {
  size_t n = strcspn(text, " ");
  rule *r = zeroed(1, sizeof *r);
  r->left = lookup(g, text, n);
  r->left->terminal = false;
  text += n;
  while (*(text += strspn(text, " "))) {
    n = strcspn(text, " ");
    symbol **right = realloc(r->right, (r->n + 1) * sizeof *right);
    if (!right)
      exit(1);
    r->right = right;
    r->right[r->n++] = lookup(g, text, n);
    text += n;
  }
  rule **tail = &g->rules;
  while (*tail)
    tail = &(*tail)->next;
  *tail = r;
}
static bool merge(bool *into, const bool *from, int n) {
  bool changed = false;
  for (int i = 0; i < n; i++)
    if (from[i] && !into[i])
      into[i] = changed = true;
  return changed;
}
static void solve(grammar *g) {
  g->end = lookup(g, "$", 1);
  for (symbol *s = g->symbols; s; s = s->next) {
    s->first = zeroed(g->count, sizeof *s->first);
    s->follow = zeroed(g->count, sizeof *s->follow);
    s->row = zeroed(g->count, sizeof *s->row);
    if (s->terminal)
      s->first[s->id] = true;
  }
  if (g->rules)
    g->rules->left->follow[g->end->id] = true;
  for (bool changed = true; changed;) {
    changed = false;
    for (rule *r = g->rules; r; r = r->next) {
      int i = 0;
      for (; i < r->n; i++) {
        changed |= merge(r->left->first, r->right[i]->first, g->count);
        if (!r->right[i]->nullable)
          break;
      }
      if (i == r->n && !r->left->nullable)
        r->left->nullable = changed = true;
      const bool *after = r->left->follow;
      bool *mine = zeroed(g->count, sizeof *mine);
      merge(mine, after, g->count);
      for (i = r->n; i-- > 0;) {
        symbol *s = r->right[i];
        if (!s->terminal)
          changed |= merge(s->follow, mine, g->count);
        if (!s->nullable)
          memset(mine, 0, g->count * sizeof *mine);
        merge(mine, s->first, g->count);
      }
      free(mine);
    }
  }
}
static int fill(grammar *g) {
  int conflicts = 0;
  for (const rule *r = g->rules; r; r = r->next) {
    bool *when = zeroed(g->count, sizeof *when);
    int i = 0;
    for (; i < r->n; i++) {
      merge(when, r->right[i]->first, g->count);
      if (!r->right[i]->nullable)
        break;
    }
    if (i == r->n)
      merge(when, r->left->follow, g->count);
    for (int t = 0; t < g->count; t++) {
      if (!when[t])
        continue;
      if (r->left->row[t])
        conflicts++;
      else
        r->left->row[t] = r;
    }
    free(when);
  }
  return conflicts;
}
typedef struct item {
  symbol *s;
  struct item *below;
} item;
static void push(item **top, symbol *s) {
  item *i = zeroed(1, sizeof *i);
  i->s = s;
  i->below = *top;
  *top = i;
}
static symbol *pop(item **top) {
  item *i = *top;
  symbol *s = i->s;
  *top = i->below;
  free(i);
  return s;
}
static bool parse(grammar *g, const char *text, int *steps) {
  item *stack = NULL;
  push(&stack, g->end);
  push(&stack, g->rules->left);
  *steps = 0;
  bool good = true;
  int count = g->count;
  while (good && stack) {
    text += strspn(text, " ");
    size_t n = strcspn(text, " ");
    symbol *token = n ? lookup(g, text, n) : g->end;
    symbol *top = pop(&stack);
    if (token->id >= count) {
      good = false;
    } else if (top->terminal) {
      good = top == token;
      text += n;
    } else {
      const rule *r = top->row[token->id];
      good = r != NULL;
      for (int i = r ? r->n : 0; i-- > 0;)
        push(&stack, r->right[i]);
      ++*steps;
    }
  }
  while (stack)
    pop(&stack);
  return good;
}
static void show(const grammar *g, const symbol *s, const char *what,
                 const bool *set) {
  printf("%s(%s):", what, s->name);
  for (const symbol *t = g->symbols; t; t = t->next)
    if (t->id < g->count && set[t->id])
      printf(" %s", t->name);
  printf("\n");
}
static void destroy(grammar *g) {
  while (g->rules) {
    rule *r = g->rules;
    g->rules = r->next;
    free(r->right);
    free(r);
  }
  while (g->symbols) {
    symbol *s = g->symbols;
    g->symbols = s->next;
    free(s->name);
    free(s->first);
    free(s->follow);
    free(s->row);
    free(s);
  }
}
int main(void) {
  grammar g = {0};
  const char *rules[] = {"E T X",   "X + T X", "X",       "T F Y",
                         "Y * F Y", "Y",       "F ( E )", "F id"};
  for (size_t i = 0; i < sizeof rules / sizeof *rules; i++)
    add_rule(&g, rules[i]);
  solve(&g);
  for (const symbol *s = g.symbols; s; s = s->next)
    if (!s->terminal) {
      show(&g, s, "first", s->first);
      show(&g, s, "follow", s->follow);
    }
  printf("%d conflicts\n", fill(&g));
  const char *texts[] = {"id + id * id", "( id + id ) * id", "id + * id",
                         "( id", "id & id"};
  for (size_t i = 0; i < sizeof texts / sizeof *texts; i++) {
    int steps;
    bool good = parse(&g, texts[i], &steps);
    printf("%s: %s, %d rules\n", texts[i], good ? "yes" : "no", steps);
  }
  destroy(&g);
  return 0;
}
