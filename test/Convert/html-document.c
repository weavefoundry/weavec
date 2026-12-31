// RFC 0061: a tree of nodes with links to the parent, the siblings and the
// last child: parsed, queried by selectors, and edited, with nodes that go in
// front of others through their back links (RFC 0043 amendment 264).
//
// RUN: %convert %s

/* A small HTML document: tokenizer over slices, a tree with parent and sibling
 * pointers, attributes, selectors, edits and serialization. */
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  const char *at;
  size_t len;
} Slice;
typedef enum { ELEMENT, TEXT, COMMENT } Kind;
typedef struct Attr {
  char *name, *value;
} Attr;
typedef struct Node {
  Kind kind;
  char *name; /* the tag, or the text */
  Attr *attrs;
  size_t nattrs;
  struct Node *parent;
  struct Node *first, *last, *next, *prev;
} Node;
typedef struct {
  Node **items;
  size_t count, cap;
} NodeList;

static char *slice_dup(Slice s) {
  char *d = malloc(s.len + 1);
  if (!d)
    exit(1);
  memcpy(d, s.at, s.len);
  d[s.len] = '\0';
  return d;
}
static bool slice_is(Slice s, const char *t) {
  return strlen(t) == s.len && memcmp(s.at, t, s.len) == 0;
}
static Node *node_new(Kind kind, Slice text) {
  Node *n = calloc(1, sizeof *n);
  if (!n)
    exit(1);
  n->kind = kind;
  n->name = slice_dup(text);
  return n;
}
static void node_free(Node *n) {
  if (!n)
    return;
  Node *c = n->first;
  while (c) {
    Node *next = c->next;
    node_free(c);
    c = next;
  }
  for (size_t i = 0; i < n->nattrs; i++) {
    free(n->attrs[i].name);
    free(n->attrs[i].value);
  }
  free(n->attrs);
  free(n->name);
  free(n);
}
static void append(Node *parent, Node *child) {
  child->parent = parent;
  child->prev = parent->last;
  child->next = NULL;
  if (parent->last)
    parent->last->next = child;
  else
    parent->first = child;
  parent->last = child;
}
static Node *detach(Node *n) {
  Node *p = n->parent;
  if (!p)
    return NULL;
  if (n->prev)
    n->prev->next = n->next;
  else
    p->first = n->next;
  if (n->next)
    n->next->prev = n->prev;
  else
    p->last = n->prev;
  n->parent = n->next = n->prev = NULL;
  return n;
}
static void set_attr(Node *n, Slice name, Slice value) {
  for (size_t i = 0; i < n->nattrs; i++)
    if (slice_is(name, n->attrs[i].name)) {
      free(n->attrs[i].value);
      n->attrs[i].value = slice_dup(value);
      return;
    }
  Attr *a = realloc(n->attrs, (n->nattrs + 1) * sizeof *a);
  if (!a)
    exit(1);
  n->attrs = a;
  n->attrs[n->nattrs].name = slice_dup(name);
  n->attrs[n->nattrs].value = slice_dup(value);
  n->nattrs++;
}
static const char *get_attr(const Node *n, const char *name) {
  for (size_t i = 0; i < n->nattrs; i++)
    if (strcmp(n->attrs[i].name, name) == 0)
      return n->attrs[i].value;
  return NULL;
}
static bool is_void(const char *name) {
  static const char *const names[] = {"br", "img", "hr", "input"};
  for (size_t i = 0; i < sizeof names / sizeof *names; i++)
    if (strcmp(names[i], name) == 0)
      return true;
  return false;
}
static Slice word(const char **p) {
  Slice s = {*p, 0};
  while (**p && (isalnum((unsigned char)**p) || **p == '-')) {
    (*p)++;
    s.len++;
  }
  return s;
}
static void skip(const char **p) {
  while (isspace((unsigned char)**p))
    (*p)++;
}
static Node *parse(const char *p) {
  Node *root = node_new(ELEMENT, (Slice){"#doc", 4});
  Node *open = root;
  while (*p) {
    if (strncmp(p, "<!--", 4) == 0) {
      const char *end = strstr(p + 4, "-->");
      if (!end)
        end = p + strlen(p);
      append(open, node_new(COMMENT, (Slice){p + 4, (size_t)(end - p - 4)}));
      p = *end ? end + 3 : end;
    } else if (p[0] == '<' && p[1] == '/') {
      p += 2;
      Slice name = word(&p);
      while (*p && *p != '>')
        p++;
      if (*p)
        p++;
      Node *n = open;
      while (n && !slice_is(name, n->name))
        n = n->parent;
      if (n && n->parent)
        open = n->parent;
    } else if (p[0] == '<' && isalpha((unsigned char)p[1])) {
      p++;
      Node *n = node_new(ELEMENT, word(&p));
      append(open, n);
      for (skip(&p); *p && *p != '>' && *p != '/'; skip(&p)) {
        Slice name = word(&p), value = {"", 0};
        if (name.len == 0) {
          p++;
          continue;
        }
        if (*p == '=') {
          p++;
          if (*p == '"') {
            value.at = ++p;
            while (*p && *p != '"') {
              p++;
              value.len++;
            }
            if (*p)
              p++;
          } else
            value = word(&p);
        }
        set_attr(n, name, value);
      }
      bool closed = *p == '/';
      while (*p && *p != '>')
        p++;
      if (*p)
        p++;
      if (!closed && !is_void(n->name))
        open = n;
    } else {
      Slice text = {p, 0};
      do {
        p++;
        text.len++;
      } while (*p && *p != '<');
      append(open, node_new(TEXT, text));
    }
  }
  return root;
}
static Node *following(Node *n, const Node *root) {
  if (n->first)
    return n->first;
  while (n && n != root) {
    if (n->next)
      return n->next;
    n = n->parent;
  }
  return NULL;
}
static bool has_class(const Node *n, const char *name, size_t len) {
  const char *c = get_attr(n, "class");
  while (c && *c) {
    size_t k = strcspn(c, " ");
    if (k == len && strncmp(c, name, len) == 0)
      return true;
    c += k;
    c += strspn(c, " ");
  }
  return false;
}
static bool matches(const Node *n, const char *sel) {
  if (n->kind != ELEMENT)
    return false;
  size_t k = strcspn(sel, ".#");
  if (k && (strlen(n->name) != k || strncmp(sel, n->name, k) != 0))
    return false;
  sel += k;
  while (*sel) {
    char kind = *sel++;
    k = strcspn(sel, ".#");
    if (kind == '.') {
      if (!has_class(n, sel, k))
        return false;
    } else {
      const char *id = get_attr(n, "id");
      if (!id || strlen(id) != k || strncmp(id, sel, k) != 0)
        return false;
    }
    sel += k;
  }
  return true;
}
static void push(NodeList *l, Node *n) {
  if (l->count == l->cap) {
    l->cap = l->cap ? l->cap * 2 : 4;
    Node **items = realloc(l->items, l->cap * sizeof *items);
    if (!items)
      exit(1);
    l->items = items;
  }
  l->items[l->count++] = n;
}
static NodeList query(Node *root, const char *sel) {
  NodeList l = {0};
  for (Node *n = root; n; n = following(n, root))
    if (matches(n, sel))
      push(&l, n);
  return l;
}
static void write_node(const Node *n, FILE *out) {
  if (n->kind == TEXT) {
    fputs(n->name, out);
    return;
  }
  if (n->kind == COMMENT) {
    fprintf(out, "<!--%s-->", n->name);
    return;
  }
  if (n->parent) {
    fprintf(out, "<%s", n->name);
    for (size_t i = 0; i < n->nattrs; i++)
      fprintf(out, " %s=\"%s\"", n->attrs[i].name, n->attrs[i].value);
    fputc('>', out);
  }
  for (const Node *c = n->first; c; c = c->next)
    write_node(c, out);
  if (n->parent && !is_void(n->name))
    fprintf(out, "</%s>", n->name);
}
static void remove_all(Node *root, const char *sel) {
  for (Node *n = root->first; n;) {
    Node *next = following(n, root);
    if (matches(n, sel)) {
      while (next && next->parent) {
        Node *up = next;
        while (up && up != n)
          up = up->parent;
        if (!up)
          break;
        next = following(next, root);
      }
      node_free(detach(n));
    }
    n = next;
  }
}
static void unwrap(Node *n) {
  Node *p = n->parent;
  if (!p)
    return;
  while (n->first) {
    Node *c = detach(n->first);
    c->parent = p;
    c->next = n;
    c->prev = n->prev;
    if (n->prev)
      n->prev->next = c;
    else
      p->first = c;
    n->prev = c;
  }
  node_free(detach(n));
}
static size_t depth(const Node *n) {
  size_t d = 0;
  while ((n = n->parent))
    d++;
  return d;
}
int main(void) {
  Node *doc =
      parse("<html><body class=\"dark wide\"><h1 id=top>Hello &amp; "
            "welcome</h1><!-- list --><ul class=\"menu\"><li class=\"item "
            "first\">One<li class=item>Two <b>bold</b> text</li></ul><p>A "
            "<em>very <i>nice</i></em> day<br/>and <img src=\"a.png\" alt=pic> "
            "more</p><div class=\"ad\"><p>Buy</p></div></body></html>");
  write_node(doc, stdout);
  puts("");
  static const char *const selectors[] = {
      "li", ".item", "li.first", "#top", "p", "body.dark.wide", "b", "nope"};
  for (size_t i = 0; i < sizeof selectors / sizeof *selectors; i++) {
    NodeList l = query(doc, selectors[i]);
    printf("%-16s %zu:", selectors[i], l.count);
    for (size_t k = 0; k < l.count; k++)
      printf(" %s@%zu", l.items[k]->name, depth(l.items[k]));
    puts("");
    free(l.items);
  }
  remove_all(doc, ".ad");
  NodeList em = query(doc, "em");
  for (size_t i = 0; i < em.count; i++)
    unwrap(em.items[i]);
  free(em.items);
  NodeList h = query(doc, "h1"), ul = query(doc, "ul");
  if (h.count && ul.count) {
    Node *n = detach(h.items[0]);
    set_attr(n, (Slice){"id", 2}, (Slice){"end", 3});
    set_attr(n, (Slice){"title", 5}, (Slice){"t", 1});
    append(ul.items[0], n);
  }
  free(h.items);
  free(ul.items);
  write_node(doc, stdout);
  puts("");
  if (doc->next)
    abort(); /* a document has no sibling */
  node_free(doc);
}
