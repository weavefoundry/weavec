// Trees of elements, built by nested calls that return their argument, and
// the changes that make one into another.
// RUN: %convert %s
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct attr {
  char *name, *value;
  struct attr *next;
} attr;
typedef struct node {
  char *tag;
  char *text;
  attr *attrs;
  struct node **kids;
  size_t nkids, cap;
} node;

static char *copy(const char *s) {
  size_t n = strlen(s) + 1;
  char *p = malloc(n);
  if (!p)
    abort();
  return memcpy(p, s, n);
}
static node *element(const char *tag) {
  node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->tag = copy(tag);
  return n;
}
static node *text(const char *s) {
  node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->text = copy(s);
  return n;
}
static void set(node *n, const char *name, const char *value) {
  for (attr *a = n->attrs; a; a = a->next)
    if (!strcmp(a->name, name)) {
      char *fresh = copy(value);
      free(a->value);
      a->value = fresh;
      return;
    }
  attr *a = malloc(sizeof *a);
  if (!a)
    abort();
  a->name = copy(name);
  a->value = copy(value);
  a->next = n->attrs;
  n->attrs = a;
}
static const char *get(const node *n, const char *name) {
  for (const attr *a = n->attrs; a; a = a->next)
    if (!strcmp(a->name, name))
      return a->value;
  return NULL;
}
static node *add(node *parent, node *kid) {
  if (parent->nkids == parent->cap) {
    size_t cap = parent->cap ? parent->cap * 2 : 2;
    node **kids = realloc(parent->kids, cap * sizeof *kids);
    if (!kids)
      abort();
    parent->kids = kids;
    parent->cap = cap;
  }
  parent->kids[parent->nkids++] = kid;
  return parent;
}
static void drop(node *n) {
  if (!n)
    return;
  for (size_t i = 0; i < n->nkids; i++)
    drop(n->kids[i]);
  free(n->kids);
  while (n->attrs) {
    attr *a = n->attrs;
    n->attrs = a->next;
    free(a->name);
    free(a->value);
    free(a);
  }
  free(n->tag);
  free(n->text);
  free(n);
}
static node *clone(const node *n) {
  node *c = n->tag ? element(n->tag) : text(n->text);
  for (const attr *a = n->attrs; a; a = a->next)
    set(c, a->name, a->value);
  for (size_t i = 0; i < n->nkids; i++)
    add(c, clone(n->kids[i]));
  return c;
}
static int patches;
static void note(const char *format, ...) {
  va_list args;
  va_start(args, format);
  printf("  ");
  vprintf(format, args);
  printf("\n");
  va_end(args);
  patches++;
}
static int same_kind(const node *a, const node *b) {
  if (!a->tag || !b->tag)
    return !a->tag && !b->tag;
  return !strcmp(a->tag, b->tag);
}
/* Changes *at until it is as `want`. */
static void patch(node **at, const node *want) {
  node *have = *at;
  if (!same_kind(have, want)) {
    note("replace %s", have->tag ? have->tag : have->text);
    *at = clone(want);
    drop(have);
    return;
  }
  if (!have->tag) {
    if (strcmp(have->text, want->text)) {
      note("text %s -> %s", have->text, want->text);
      free(have->text);
      have->text = copy(want->text);
    }
    return;
  }
  for (attr **at = &have->attrs; *at;) {
    attr *a = *at;
    if (get(want, a->name)) {
      at = &a->next;
      continue;
    }
    note("unset %s", a->name);
    *at = a->next;
    free(a->name);
    free(a->value);
    free(a);
  }
  for (const attr *a = want->attrs; a; a = a->next) {
    const char *old = get(have, a->name);
    if (!old || strcmp(old, a->value)) {
      note("set %s=%s", a->name, a->value);
      set(have, a->name, a->value);
    }
  }
  size_t i = 0;
  for (; i < want->nkids; i++) {
    if (i < have->nkids)
      patch(&have->kids[i], want->kids[i]);
    else {
      note("append %s",
           want->kids[i]->tag ? want->kids[i]->tag : want->kids[i]->text);
      add(have, clone(want->kids[i]));
    }
  }
  while (have->nkids > want->nkids) {
    node *last = have->kids[--have->nkids];
    note("remove %s", last->tag ? last->tag : last->text);
    drop(last);
  }
}
static void render(const node *n, int depth) {
  printf("%*s", depth * 2, "");
  if (!n->tag) {
    printf("%s\n", n->text);
    return;
  }
  printf("<%s", n->tag);
  for (const attr *a = n->attrs; a; a = a->next)
    printf(" %s=%s", a->name, a->value);
  printf(">\n");
  for (size_t i = 0; i < n->nkids; i++)
    render(n->kids[i], depth + 1);
}
int main(void) {
  node *page = element("div");
  set(page, "class", "list");
  set(page, "id", "x");
  add(page, add(element("h1"), text("Tasks")));
  add(page, add(element("p"), text("one")));
  add(page, add(element("p"), text("two")));
  add(page, text("end"));
  node *next = element("div");
  set(next, "class", "list done");
  set(next, "title", "t");
  add(next, add(element("h2"), text("Tasks")));
  node *p = add(element("p"), text("uno"));
  set(p, "lang", "es");
  add(next, p);
  add(next, add(element("p"), text("two")));
  render(page, 0);
  patch(&page, next);
  render(page, 0);
  add(next, text("tail"));
  add(next, add(add(element("ul"), element("li")), text("b")));
  patch(&page, next);
  render(page, 0);
  int before = patches;
  patch(&page, next);
  printf("%d patches, then %d\n", before, patches - before);
  drop(page);
  drop(next);
  return 0;
}
