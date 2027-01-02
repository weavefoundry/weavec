// A search index with posting lists, phrases, and lists of documents passed
// by value.
// RUN: %convert %s
#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  int doc;
  int *at;
  int n, cap;
} posting;
typedef struct term {
  char *word;
  posting *posts;
  int n, cap;
  struct term *left, *right;
} term;
typedef struct {
  char *title;
  int words;
  bool gone;
} doc;
typedef struct {
  term *root;
  doc *docs;
  int n_docs, cap_docs, live;
} catalog;
typedef struct {
  int *ids;
  int n;
} result;

static void *must(void *p) {
  if (!p)
    abort();
  return p;
}
static char *word_at(const char **text) {
  while (**text && !isalnum((unsigned char)**text))
    ++*text;
  const char *from = *text;
  while (isalnum((unsigned char)**text))
    ++*text;
  size_t n = (size_t)(*text - from);
  if (!n)
    return NULL;
  char *w = must(malloc(n + 1));
  for (size_t i = 0; i < n; i++)
    w[i] = (char)tolower((unsigned char)from[i]);
  w[n] = 0;
  return w;
}
static term *term_get(term **root, char *word) {
  term **at = root;
  while (*at) {
    int c = strcmp(word, (*at)->word);
    if (!c) {
      free(word);
      return *at;
    }
    at = c < 0 ? &(*at)->left : &(*at)->right;
  }
  term *t = must(calloc(1, sizeof *t));
  t->word = word;
  *at = t;
  return t;
}
static const term *term_find(const term *t, const char *word) {
  while (t) {
    int c = strcmp(word, t->word);
    if (!c)
      return t;
    t = c < 0 ? t->left : t->right;
  }
  return NULL;
}
static void term_add(term *t, int doc, int at) {
  if (!t->n || t->posts[t->n - 1].doc != doc) {
    if (t->n == t->cap) {
      t->cap = t->cap ? t->cap * 2 : 2;
      t->posts = must(realloc(t->posts, (size_t)t->cap * sizeof *t->posts));
    }
    t->posts[t->n++] = (posting){.doc = doc};
  }
  posting *p = &t->posts[t->n - 1];
  if (p->n == p->cap) {
    p->cap = p->cap * 2 + 2;
    p->at = must(realloc(p->at, (size_t)p->cap * sizeof *p->at));
  }
  p->at[p->n++] = at;
}
static int index_add(catalog *c, const char *title, const char *text) {
  if (c->n_docs == c->cap_docs) {
    c->cap_docs = c->cap_docs ? c->cap_docs * 2 : 4;
    c->docs = must(realloc(c->docs, (size_t)c->cap_docs * sizeof *c->docs));
  }
  int id = c->n_docs++;
  c->docs[id] = (doc){.title = must(strdup(title))};
  c->live++;
  for (char *w; (w = word_at(&text));)
    term_add(term_get(&c->root, w), id, c->docs[id].words++);
  return id;
}
static void term_drop(term *t, int doc) {
  if (!t)
    return;
  term_drop(t->left, doc);
  term_drop(t->right, doc);
  for (int i = 0; i < t->n; i++)
    if (t->posts[i].doc == doc) {
      free(t->posts[i].at);
      memmove(&t->posts[i], &t->posts[i + 1],
              (size_t)(t->n - i - 1) * sizeof *t->posts);
      t->n--;
      break;
    }
}
static void index_remove(catalog *c, int id) {
  if (id < 0 || id >= c->n_docs || c->docs[id].gone)
    return;
  term_drop(c->root, id);
  free(c->docs[id].title);
  c->docs[id].title = NULL;
  c->docs[id].gone = true;
  c->live--;
}
static result all_of(const term *t) {
  result r = {0};
  if (!t || !t->n)
    return r;
  r.ids = must(malloc((size_t)t->n * sizeof *r.ids));
  for (int i = 0; i < t->n; i++)
    r.ids[r.n++] = t->posts[i].doc;
  return r;
}
static result both(result a, result b) {
  int n = 0;
  for (int i = 0, k = 0; i < a.n && k < b.n;) {
    if (a.ids[i] < b.ids[k])
      i++;
    else if (a.ids[i] > b.ids[k])
      k++;
    else
      a.ids[n++] = a.ids[i++], k++;
  }
  a.n = n;
  free(b.ids);
  return a;
}
static result either(result a, result b) {
  result r = {.ids = a.n + b.n
                         ? must(malloc((size_t)(a.n + b.n) * sizeof *r.ids))
                         : NULL};
  int i = 0, k = 0;
  while (i < a.n || k < b.n) {
    int next =
        k == b.n || (i < a.n && a.ids[i] <= b.ids[k]) ? a.ids[i] : b.ids[k];
    if (i < a.n && a.ids[i] == next)
      i++;
    if (k < b.n && b.ids[k] == next)
      k++;
    r.ids[r.n++] = next;
  }
  free(a.ids);
  free(b.ids);
  return r;
}
static const posting *in_doc(const term *t, int doc) {
  for (int i = 0; t && i < t->n; i++)
    if (t->posts[i].doc == doc)
      return &t->posts[i];
  return NULL;
}
static bool has(const posting *p, int at) {
  for (int i = 0; p && i < p->n; i++)
    if (p->at[i] == at)
      return true;
  return false;
}
static result phrase(const catalog *c, const char *text) {
  char *words[8];
  int n = 0;
  while (n < 8 && (words[n] = word_at(&text)))
    n++;
  result r = n ? all_of(term_find(c->root, words[0])) : (result){0};
  int kept = 0;
  for (int i = 0; i < r.n; i++) {
    const posting *first = in_doc(term_find(c->root, words[0]), r.ids[i]);
    bool found = false;
    for (int k = 0; first && k < first->n && !found; k++) {
      found = true;
      for (int w = 1; w < n && found; w++)
        found = has(in_doc(term_find(c->root, words[w]), r.ids[i]),
                    first->at[k] + w);
    }
    if (found)
      r.ids[kept++] = r.ids[i];
  }
  r.n = kept;
  while (n > 0)
    free(words[--n]);
  return r;
}
/* "a b" is both, "a , b" is either, "'a b'" is a phrase. */
static result query(const catalog *c, const char *text) {
  result r = {0};
  bool first = true, other = false;
  while (*text) {
    if (*text == ',') {
      other = true;
      text++;
      continue;
    }
    if (!isalnum((unsigned char)*text) && *text != '\'') {
      text++;
      continue;
    }
    result next;
    if (*text == '\'') {
      const char *end = strchr(text + 1, '\'');
      if (!end)
        break;
      char *part = must(strndup(text + 1, (size_t)(end - text - 1)));
      next = phrase(c, part);
      free(part);
      text = end + 1;
    } else {
      char *w = word_at(&text);
      if (!w)
        break;
      next = all_of(term_find(c->root, w));
      free(w);
    }
    r = first ? next : other ? either(r, next) : both(r, next);
    first = other = false;
  }
  return r;
}
static void ask(const catalog *c, const char *text) {
  result r = query(c, text);
  printf("%s:", text);
  for (int i = 0; i < r.n; i++)
    printf(" %s", c->docs[r.ids[i]].title);
  printf("\n");
  free(r.ids);
}
static void term_free(term *t) {
  if (!t)
    return;
  term_free(t->left);
  term_free(t->right);
  for (int i = 0; i < t->n; i++)
    free(t->posts[i].at);
  free(t->posts);
  free(t->word);
  free(t);
}
static void catalog_free(catalog *c) {
  term_free(c->root);
  for (int i = 0; i < c->n_docs; i++)
    free(c->docs[i].title);
  free(c->docs);
  memset(c, 0, sizeof *c);
}

int main(void) {
  catalog c = {0};
  index_add(&c, "tea",
            "Boil the water, warm the pot, and pour the water on the tea.");
  int soup = index_add(&c, "soup", "Warm the water in the pot; add salt.");
  index_add(&c, "salad", "Add salt and oil. No pot!");
  ask(&c, "pot water");
  ask(&c, "salt , tea");
  ask(&c, "'the water'");
  ask(&c, "'the pot' warm");
  ask(&c, "'no such' , oil");
  index_remove(&c, soup);
  index_remove(&c, soup);
  ask(&c, "pot");
  ask(&c, "'add salt'");
  catalog_free(&c);
  return 0;
}
