// An inverted index and its queries: a table that is moved when it grows, and
// structs that hold an array and are returned by value.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  int *ids;
  int n, cap;
} Postings;
typedef struct {
  char *word;
  Postings docs;
} Term;
typedef struct {
  Term *terms;
  int n, cap;
  char **names;
  int docs, docs_cap;
} Index;
typedef struct {
  const char *at;
  const Index *ix;
  bool bad;
} Query;

static unsigned hash(const char *s, size_t n) {
  unsigned h = 2166136261u;
  for (size_t i = 0; i < n; i++)
    h = (h ^ (unsigned char)s[i]) * 16777619u;
  return h;
}

static bool add_id(Postings *p, int id) {
  if (p->n && p->ids[p->n - 1] == id)
    return true;
  if (p->n == p->cap) {
    int cap = p->cap ? p->cap * 2 : 4;
    int *ids = realloc(p->ids, (size_t)cap * sizeof *ids);
    if (!ids)
      return false;
    p->ids = ids;
    p->cap = cap;
  }
  p->ids[p->n++] = id;
  return true;
}

static Term *slot(Term *terms, int cap, const char *word, size_t len) {
  unsigned i = hash(word, len) & (unsigned)(cap - 1);
  while (terms[i].word && (strlen(terms[i].word) != len ||
                           memcmp(terms[i].word, word, len) != 0))
    i = (i + 1) & (unsigned)(cap - 1);
  return &terms[i];
}

static bool grow(Index *ix) {
  int cap = ix->cap ? ix->cap * 2 : 8;
  Term *terms = calloc((size_t)cap, sizeof *terms);
  if (!terms)
    return false;
  for (int i = 0; i < ix->cap; i++)
    if (ix->terms[i].word)
      *slot(terms, cap, ix->terms[i].word, strlen(ix->terms[i].word)) =
          ix->terms[i];
  free(ix->terms);
  ix->terms = terms;
  ix->cap = cap;
  return true;
}

static bool add_word(Index *ix, const char *word, size_t len, int doc) {
  if ((ix->n + 1) * 4 > ix->cap * 3 && !grow(ix))
    return false;
  Term *t = slot(ix->terms, ix->cap, word, len);
  if (!t->word) {
    t->word = strndup(word, len);
    if (!t->word)
      return false;
    ix->n++;
  }
  return add_id(&t->docs, doc);
}

static int add_document(Index *ix, const char *name, const char *text) {
  if (ix->docs == ix->docs_cap) {
    int cap = ix->docs_cap ? ix->docs_cap * 2 : 4;
    char **names = realloc(ix->names, (size_t)cap * sizeof *names);
    if (!names)
      return -1;
    ix->names = names;
    ix->docs_cap = cap;
  }
  int id = ix->docs;
  ix->names[id] = strdup(name);
  if (!ix->names[id])
    return -1;
  ix->docs++;
  while (*text) {
    while (*text && !isalnum((unsigned char)*text))
      text++;
    const char *start = text;
    while (isalnum((unsigned char)*text))
      text++;
    if (text > start && !add_word(ix, start, (size_t)(text - start), id))
      return -1;
  }
  return id;
}

static Postings merge(const Postings *a, const Postings *b, char op) {
  Postings out = {0};
  int i = 0, j = 0;
  while (i < a->n || j < b->n) {
    if (j == b->n || (i < a->n && a->ids[i] < b->ids[j])) {
      if (op != '&')
        add_id(&out, a->ids[i]);
      i++;
    } else if (i == a->n || b->ids[j] < a->ids[i]) {
      if (op == '|')
        add_id(&out, b->ids[j]);
      j++;
    } else {
      if (op != '-')
        add_id(&out, a->ids[i]);
      i++;
      j++;
    }
  }
  return out;
}

static Postings parse_or(Query *q);
static void spaces(Query *q) {
  while (*q->at == ' ')
    q->at++;
}

static Postings parse_word(Query *q) {
  spaces(q);
  if (*q->at == '(') {
    q->at++;
    Postings p = parse_or(q);
    spaces(q);
    if (*q->at == ')')
      q->at++;
    else
      q->bad = true;
    return p;
  }
  const char *start = q->at;
  while (isalnum((unsigned char)*q->at))
    q->at++;
  Postings out = {0};
  if (q->at == start) {
    q->bad = true;
    return out;
  }
  if (!q->ix->cap)
    return out;
  const Term *t =
      slot(q->ix->terms, q->ix->cap, start, (size_t)(q->at - start));
  for (int i = 0; i < t->docs.n; i++)
    add_id(&out, t->docs.ids[i]);
  return out;
}

static Postings parse_and(Query *q) {
  Postings left = parse_word(q);
  for (;;) {
    spaces(q);
    char op = *q->at;
    if (op != '&' && op != '-')
      return left;
    q->at++;
    Postings right = parse_word(q);
    Postings both = merge(&left, &right, op);
    free(left.ids);
    free(right.ids);
    left = both;
  }
}

static Postings parse_or(Query *q) {
  Postings left = parse_and(q);
  for (;;) {
    spaces(q);
    if (*q->at != '|')
      return left;
    q->at++;
    Postings right = parse_and(q);
    Postings both = merge(&left, &right, '|');
    free(left.ids);
    free(right.ids);
    left = both;
  }
}

static void ask(const Index *ix, const char *text) {
  Query q = {text, ix, false};
  Postings p = parse_or(&q);
  printf("%s:", text);
  if (q.bad || *q.at)
    printf(" syntax error at %d", (int)(q.at - text));
  else
    for (int i = 0; i < p.n; i++)
      printf(" %s", ix->names[p.ids[i]]);
  printf("\n");
  free(p.ids);
}

static int by_count(const void *a, const void *b) {
  const Term *x = *(const Term *const *)a, *y = *(const Term *const *)b;
  if (x->docs.n != y->docs.n)
    return y->docs.n - x->docs.n;
  return strcmp(x->word, y->word);
}

static void top(const Index *ix, int most) {
  const Term **all = malloc((size_t)ix->n * sizeof *all);
  if (!all)
    return;
  int n = 0;
  for (int i = 0; i < ix->cap; i++)
    if (ix->terms[i].word)
      all[n++] = &ix->terms[i];
  qsort(all, (size_t)n, sizeof *all, by_count);
  for (int i = 0; i < n && i < most; i++)
    printf("%s=%d ", all[i]->word, all[i]->docs.n);
  printf("\n");
  free(all);
}

static void index_free(Index *ix) {
  for (int i = 0; i < ix->cap; i++) {
    free(ix->terms[i].word);
    free(ix->terms[i].docs.ids);
  }
  for (int i = 0; i < ix->docs; i++)
    free(ix->names[i]);
  free(ix->terms);
  free(ix->names);
  *ix = (Index){0};
}

int main(void) {
  Index ix = {0};
  add_document(&ix, "one", "the quick brown fox jumps over the lazy dog");
  add_document(&ix, "two", "a lazy cat and a quick mouse");
  add_document(&ix, "three", "the dog and the cat sleep");
  ask(&ix, "lazy & quick");
  ask(&ix, "(dog | mouse) - fox");
  ask(&ix, "cat & (dog | mouse)");
  ask(&ix, "nothing | fox");
  ask(&ix, "cat & ");
  ask(&ix, "(cat");
  top(&ix, 4);
  index_free(&ix);
  return 0;
}
