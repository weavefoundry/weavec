// A satisfiability solver: clauses that two lists of watches refer to, and
// a reader of DIMACS files.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int lit;
struct clause {
  int size;
  lit lits[];
};
struct watch {
  struct clause **items;
  int count, cap;
};
struct solver {
  int vars;
  signed char *value;    /* by variable: 0 none, 1 true, -1 false */
  struct watch *watches; /* by literal */
  struct clause **clauses;
  int nclauses, cclauses;
  lit *trail;
  int ntrail, head;
  int *marks;
  int nmarks;
  long decisions, propagations;
};
static int index_of(lit l) { return l > 0 ? 2 * l : -2 * l + 1; }
static int value_of(const struct solver *s, lit l) {
  return l > 0 ? s->value[l] : -s->value[-l];
}

static bool watch_add(struct watch *w, struct clause *c) {
  if (w->count == w->cap) {
    int cap = w->cap ? 2 * w->cap : 4;
    struct clause **items = realloc(w->items, cap * sizeof *items);
    if (!items)
      return false;
    w->items = items;
    w->cap = cap;
  }
  w->items[w->count++] = c;
  return true;
}
static void solver_free(struct solver *s) {
  if (!s)
    return;
  if (s->watches)
    for (int i = 0; i < 2 * s->vars + 2; i++)
      free(s->watches[i].items);
  free(s->watches);
  for (int i = 0; i < s->nclauses; i++)
    free(s->clauses[i]);
  free(s->clauses);
  free(s->value);
  free(s->trail);
  free(s->marks);
  free(s);
}
static struct solver *solver_new(int vars) {
  struct solver *s = calloc(1, sizeof *s);
  if (!s)
    return NULL;
  s->vars = vars;
  s->value = calloc(vars + 1, 1);
  s->watches = calloc(2 * vars + 2, sizeof *s->watches);
  s->trail = calloc(vars + 1, sizeof *s->trail);
  s->marks = calloc(vars + 1, sizeof *s->marks);
  if (!s->value || !s->watches || !s->trail || !s->marks) {
    solver_free(s);
    return NULL;
  }
  return s;
}
static bool assign(struct solver *s, lit l) {
  int v = value_of(s, l);
  if (v)
    return v > 0;
  s->value[abs(l)] = l > 0 ? 1 : -1;
  s->trail[s->ntrail++] = l;
  return true;
}
static bool add_clause(struct solver *s, const lit *lits, int n) {
  if (n == 0)
    return false;
  if (n == 1)
    return assign(s, lits[0]);
  struct clause *c = malloc(sizeof *c + n * sizeof(lit));
  if (!c)
    return false;
  c->size = n;
  memcpy(c->lits, lits, n * sizeof(lit));
  if (s->nclauses == s->cclauses) {
    int cap = s->cclauses ? 2 * s->cclauses : 8;
    struct clause **grown = realloc(s->clauses, cap * sizeof *grown);
    if (!grown) {
      free(c);
      return false;
    }
    s->clauses = grown;
    s->cclauses = cap;
  }
  s->clauses[s->nclauses++] = c;
  return watch_add(&s->watches[index_of(-c->lits[0])], c) &&
         watch_add(&s->watches[index_of(-c->lits[1])], c);
}
static bool propagate(struct solver *s) {
  while (s->head < s->ntrail) {
    lit l = s->trail[s->head++];
    struct watch *w = &s->watches[index_of(l)];
    int kept = 0;
    for (int i = 0; i < w->count; i++) {
      struct clause *c = w->items[i];
      s->propagations++;
      if (c->lits[0] == -l) {
        c->lits[0] = c->lits[1];
        c->lits[1] = -l;
      }
      if (value_of(s, c->lits[0]) > 0) {
        w->items[kept++] = c;
        continue;
      }
      bool moved = false;
      for (int k = 2; k < c->size; k++)
        if (value_of(s, c->lits[k]) >= 0) {
          c->lits[1] = c->lits[k];
          c->lits[k] = -l;
          if (!watch_add(&s->watches[index_of(-c->lits[1])], c))
            abort();
          moved = true;
          break;
        }
      if (moved)
        continue;
      w->items[kept++] = c;
      if (!assign(s, c->lits[0])) {
        while (++i < w->count)
          w->items[kept++] = w->items[i];
        w->count = kept;
        return false;
      }
    }
    w->count = kept;
  }
  return true;
}
static void undo(struct solver *s, int to) {
  while (s->ntrail > to)
    s->value[abs(s->trail[--s->ntrail])] = 0;
  s->head = to;
}
static bool solve(struct solver *s) {
  if (!propagate(s))
    return false;
  int v = 1;
  while (v <= s->vars && s->value[v])
    v++;
  if (v > s->vars)
    return true;
  int mark = s->ntrail;
  for (int sign = 1; sign >= -1; sign -= 2) {
    s->decisions++;
    assign(s, sign * v);
    if (solve(s))
      return true;
    undo(s, mark);
  }
  return false;
}
static struct solver *parse(const char *text) {
  struct solver *s = NULL;
  lit buffer[16];
  int n = 0;
  for (const char *p = text; *p;) {
    while (isspace((unsigned char)*p))
      p++;
    if (*p == 'c') {
      while (*p && *p != '\n')
        p++;
      continue;
    }
    if (*p == 'p') {
      int vars = 0, clauses = 0;
      if (s || sscanf(p, "p cnf %d %d", &vars, &clauses) != 2)
        goto fail;
      s = solver_new(vars);
      if (!s)
        return NULL;
      while (*p && *p != '\n')
        p++;
      continue;
    }
    if (!*p)
      break;
    char *end;
    long l = strtol(p, &end, 10);
    if (end == p || !s || labs(l) > s->vars)
      goto fail;
    p = end;
    if (l) {
      if (n == 16)
        goto fail;
      buffer[n++] = (lit)l;
    } else {
      if (!add_clause(s, buffer, n))
        goto fail;
      n = 0;
    }
  }
  return s;
fail:
  solver_free(s);
  return NULL;
}
static void run(const char *name, const char *text) {
  struct solver *s = parse(text);
  if (!s) {
    printf("%s: cannot read\n", name);
    return;
  }
  if (solve(s)) {
    printf("%s: sat", name);
    for (int v = 1; v <= s->vars; v++)
      printf(" %d", s->value[v] > 0 ? v : -v);
    printf("\n");
  } else
    printf("%s: unsat\n", name);
  printf("  %ld decisions, %ld visits\n", s->decisions, s->propagations);
  solver_free(s);
}
int main(void) {
  run("small", "c a comment\np cnf 4 4\n1 -2 0\n2 3 0\n-1 -3 4 0\n-4 2 0\n");
  run("pigeons", "p cnf 6 9\n1 2 0\n3 4 0\n5 6 0\n-1 -3 0\n-1 -5 0\n-3 -5 "
                 "0\n-2 -4 0\n-2 -6 0\n-4 -6 0\n");
  run("broken", "p cnf 2 1\n1 9 0\n");
  return 0;
}
