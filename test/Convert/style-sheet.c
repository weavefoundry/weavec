// A style sheet engine: parses rules, matches them against a document tree,
// and cascades by specificity.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct decl {
  char *property, *value;
  bool important;
  struct decl *next;
} decl;

typedef struct simple {
  char *tag, *id;
  char **classes;
  int nclasses;
  char combinator; /* how the one to the left relates: ' ', '>' or 0 */
  struct simple *left;
} simple;

typedef struct rule {
  simple *selector;
  int specificity, order;
  decl *decls;
  struct rule *next;
} rule;

typedef struct {
  rule *first, *last;
  int count;
  char *error;
} sheet;

typedef struct element {
  const char *tag, *id, *classes;
  struct element *parent, *child, *sibling;
  decl *style;
} element;

static void oom(void) {
  fputs("no memory\n", stderr);
  exit(2);
}
static char *slice(const char *from, const char *to) {
  size_t n = (size_t)(to - from);
  char *s = malloc(n + 1);
  if (!s)
    oom();
  memcpy(s, from, n);
  s[n] = '\0';
  return s;
}
static const char *space(const char *p) {
  for (;;) {
    while (isspace((unsigned char)*p))
      p++;
    if (p[0] != '/' || p[1] != '*')
      return p;
    const char *end = strstr(p + 2, "*/");
    if (!end)
      return p + strlen(p);
    p = end + 2;
  }
}
static bool is_name(char c) {
  return isalnum((unsigned char)c) || c == '-' || c == '_';
}
static char *name(const char **p) {
  const char *from = *p;
  while (is_name(**p))
    ++*p;
  return *p == from ? NULL : slice(from, *p);
}

static void decl_free(decl *d) {
  while (d) {
    decl *next = d->next;
    free(d->property);
    free(d->value);
    free(d);
    d = next;
  }
}
static void simple_free(simple *s) {
  if (!s)
    return;
  simple_free(s->left);
  for (int i = 0; i < s->nclasses; i++)
    free(s->classes[i]);
  free(s->classes);
  free(s->tag);
  free(s->id);
  free(s);
}

static simple *parse_simple(const char **p) {
  simple *s = calloc(1, sizeof *s);
  if (!s)
    oom();
  bool any = false;
  if (**p == '*') {
    ++*p;
    any = true;
  } else if (is_name(**p)) {
    s->tag = name(p);
    any = true;
  }
  while (**p == '.' || **p == '#') {
    char kind = *(*p)++;
    char *n = name(p);
    if (!n) {
      any = false;
      break;
    }
    any = true;
    if (kind == '#') {
      free(s->id);
      s->id = n;
      continue;
    }
    char **more = realloc(s->classes, (size_t)(s->nclasses + 1) * sizeof *more);
    if (!more)
      oom();
    s->classes = more;
    s->classes[s->nclasses++] = n;
  }
  if (!any) {
    simple_free(s);
    return NULL;
  }
  return s;
}

static simple *parse_selector(const char **p, int *specificity) {
  simple *right = NULL;
  *specificity = 0;
  char combinator = 0;
  for (;;) {
    simple *s = parse_simple(p);
    if (!s) {
      simple_free(right);
      return NULL;
    }
    *specificity += (s->id ? 100 : 0) + 10 * s->nclasses + (s->tag ? 1 : 0);
    s->left = right;
    s->combinator = combinator;
    right = s;
    const char *at = *p;
    *p = space(*p);
    if (**p == '>') {
      ++*p;
      *p = space(*p);
      combinator = '>';
    } else if (*p != at && **p != ',' && **p != '{' && **p) {
      combinator = ' ';
    } else {
      return right;
    }
  }
}

static decl *parse_block(const char **p, char **error) {
  decl *first = NULL, **tail = &first;
  *p = space(*p);
  while (**p && **p != '}') {
    char *property = name(p);
    *p = space(*p);
    if (!property || **p != ':') {
      *error = slice(*p, *p + strcspn(*p, "\n;}"));
      free(property);
      decl_free(first);
      return NULL;
    }
    *p = space(*p + 1);
    const char *from = *p, *to = from + strcspn(from, ";}");
    *p = to;
    while (to > from && isspace((unsigned char)to[-1]))
      to--;
    decl *d = calloc(1, sizeof *d);
    if (!d)
      oom();
    d->property = property;
    if (to - from > 10 && strncmp(to - 10, "!important", 10) == 0) {
      d->important = true;
      to -= 10;
      while (to > from && isspace((unsigned char)to[-1]))
        to--;
    }
    d->value = slice(from, to);
    *tail = d;
    tail = &d->next;
    if (**p == ';')
      *p = space(*p + 1);
  }
  if (**p == '}')
    ++*p;
  return first;
}

static void sheet_add(sheet *sh, rule *r) {
  r->order = sh->count++;
  if (sh->last)
    sh->last->next = r;
  else
    sh->first = r;
  sh->last = r;
}

static bool sheet_parse(sheet *sh, const char *text) {
  const char *p = space(text);
  while (*p) {
    int specificity;
    simple *selector = parse_selector(&p, &specificity);
    if (!selector || *p != '{') {
      simple_free(selector);
      free(sh->error);
      sh->error = slice(p, p + strcspn(p, "\n"));
      return false;
    }
    p++;
    char *error = NULL;
    decl *decls = parse_block(&p, &error);
    if (error) {
      simple_free(selector);
      free(sh->error);
      sh->error = error;
      return false;
    }
    rule *r = calloc(1, sizeof *r);
    if (!r)
      oom();
    r->selector = selector;
    r->specificity = specificity;
    r->decls = decls;
    sheet_add(sh, r);
    p = space(p);
  }
  return true;
}
static void sheet_free(sheet *sh) {
  while (sh->first) {
    rule *r = sh->first;
    sh->first = r->next;
    simple_free(r->selector);
    decl_free(r->decls);
    free(r);
  }
  sh->last = NULL;
  free(sh->error);
  sh->error = NULL;
}

static bool has_class(const element *e, const char *class) {
  size_t n = strlen(class);
  for (const char *p = e->classes; p && *p;) {
    size_t k = strcspn(p, " ");
    if (k == n && memcmp(p, class, n) == 0)
      return true;
    p += k;
    p += strspn(p, " ");
  }
  return false;
}
static bool matches_simple(const element *e, const simple *s) {
  if (s->tag && strcmp(s->tag, e->tag) != 0)
    return false;
  if (s->id && (!e->id || strcmp(s->id, e->id) != 0))
    return false;
  for (int i = 0; i < s->nclasses; i++)
    if (!has_class(e, s->classes[i]))
      return false;
  return true;
}
static bool matches(const element *e, const simple *s) {
  if (!matches_simple(e, s))
    return false;
  if (!s->left)
    return true;
  for (const element *up = e->parent; up; up = up->parent) {
    if (matches(up, s->left))
      return true;
    if (s->combinator == '>')
      return false;
  }
  return false;
}

static void set_style(element *e, const decl *d) {
  for (decl *have = e->style; have; have = have->next)
    if (strcmp(have->property, d->property) == 0) {
      if (have->important && !d->important)
        return;
      char *value = strdup(d->value);
      if (!value)
        oom();
      free(have->value);
      have->value = value;
      have->important = d->important;
      return;
    }
  decl *n = malloc(sizeof *n);
  if (!n)
    oom();
  *n = *d;
  n->property = strdup(d->property);
  n->value = strdup(d->value);
  if (!n->property || !n->value)
    oom();
  n->next = e->style;
  e->style = n;
}

static int by_weight(const void *a, const void *b) {
  const rule *x = *(const rule *const *)a, *y = *(const rule *const *)b;
  return x->specificity != y->specificity ? x->specificity - y->specificity
                                          : x->order - y->order;
}
static void style(const sheet *sh, element *e) {
  const rule **found = malloc((size_t)(sh->count + 1) * sizeof *found);
  if (!found)
    oom();
  int n = 0;
  for (const rule *r = sh->first; r; r = r->next)
    if (matches(e, r->selector))
      found[n++] = r;
  qsort(found, (size_t)n, sizeof *found, by_weight);
  for (int i = 0; i < n; i++)
    for (const decl *d = found[i]->decls; d; d = d->next)
      set_style(e, d);
  free(found);
  for (element *c = e->child; c; c = c->sibling)
    style(sh, c);
}

static element *element_new(const char *tag, const char *id,
                            const char *classes) {
  element *e = calloc(1, sizeof *e);
  if (!e)
    oom();
  e->tag = tag;
  e->id = id;
  e->classes = classes;
  return e;
}
static element *append(element *parent, element *e) {
  e->parent = parent;
  element **at = &parent->child;
  while (*at)
    at = &(*at)->sibling;
  *at = e;
  return e;
}
static void element_free(element *e) {
  while (e) {
    element *next = e->sibling;
    element_free(e->child);
    decl_free(e->style);
    free(e);
    e = next;
  }
}
static void show(const element *e, int depth) {
  for (; e; e = e->sibling) {
    printf("%*s%s", 2 * depth, "", e->tag);
    for (const decl *d = e->style; d; d = d->next)
      printf(" %s=%s%s", d->property, d->value, d->important ? "!" : "");
    printf("\n");
    show(e->child, depth + 1);
  }
}

int main(void) {
  sheet sh = {0};
  bool ok = sheet_parse(
      &sh,
      "/* base */ * { color: black }\n"
      "p { color: gray; margin: 1em }\n"
      ".note { color: blue !important; }\n"
      "#main > p.note { color: red; border : 1px solid ; }\n"
      "ul li { margin: 0 }\nbody ul > li.last { margin: 2px; color: green }\n");
  printf("%d rules, %d\n", sh.count, ok);
  element *body = element_new("body", NULL, NULL);
  element *main_part = append(body, element_new("div", "main", NULL));
  append(main_part, element_new("p", NULL, "big note"));
  element *p = append(main_part, element_new("p", NULL, NULL));
  append(p, element_new("em", NULL, "note"));
  element *ul = append(body, element_new("ul", NULL, NULL));
  append(ul, element_new("li", NULL, "first"));
  append(ul, element_new("li", NULL, "x last"));
  style(&sh, body);
  show(body, 0);
  printf("%d", sheet_parse(&sh, "a { b: c }\nd e { f g }"));
  printf(" %s\n", sh.error ? sh.error : "none");
  printf("%d", sheet_parse(&sh, "a > { }"));
  printf(" %s %d\n", sh.error ? sh.error : "none", sh.count);
  element_free(body);
  sheet_free(&sh);
  return 0;
}
