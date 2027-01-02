// The model of a terminal multiplexer: sessions of windows of panes that
// are split in a tree and closed again, and the commands that do it. The
// pane that is looked at is no owner, and is set with the one that is.
// RUN: %convert %s
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct pane {
  int id;
  char *title;
  char **lines;
  size_t nlines, caplines;
};
enum split { LEAF, HORIZONTAL, VERTICAL };
struct node {
  enum split split;
  struct node *parent;
  struct pane *pane;
  struct node *first, *second;
  int ratio;
};
struct window {
  char *name;
  struct node *root;
  struct node *focus;
  struct window *next, *prev;
};
struct session {
  char *name;
  struct window *windows, *current;
  int next_pane;
  struct session *next;
};
struct server {
  struct session *sessions;
  char error[80];
};

static void *must(void *p) {
  if (!p) {
    fputs("out of memory\n", stderr);
    abort();
  }
  return p;
}
static char *copy(const char *s) {
  return strcpy(must(malloc(strlen(s) + 1)), s);
}
static bool fail(struct server *s, const char *why, const char *what) {
  snprintf(s->error, sizeof s->error, "%s: %s", why, what);
  return false;
}
static struct pane *pane_new(int id, const char *title) {
  struct pane *p = must(calloc(1, sizeof *p));
  p->id = id;
  p->title = copy(title);
  return p;
}
static void pane_free(struct pane *p) {
  if (!p)
    return;
  for (size_t i = 0; i < p->nlines; i++)
    free(p->lines[i]);
  free(p->lines);
  free(p->title);
  free(p);
}
static void pane_print(struct pane *p, const char *line) {
  if (p->nlines == p->caplines) {
    p->caplines = p->caplines ? p->caplines * 2 : 2;
    p->lines = must(realloc(p->lines, p->caplines * sizeof *p->lines));
  }
  p->lines[p->nlines++] = copy(line);
}
static struct node *node_leaf(struct pane *pane) {
  struct node *n = must(calloc(1, sizeof *n));
  n->pane = pane;
  n->ratio = 50;
  return n;
}
static void node_free(struct node *n) {
  if (!n)
    return;
  node_free(n->first);
  node_free(n->second);
  pane_free(n->pane);
  free(n);
}
/* Splits the leaf: its pane moves to the first child, and `pane` is the second,
 * which is returned. */
static struct node *node_split(struct node *n, enum split how,
                               struct pane *pane) {
  n->first = node_leaf(n->pane);
  n->second = node_leaf(pane);
  n->pane = NULL;
  n->first->parent = n->second->parent = n;
  n->split = how;
  return n->second;
}
static struct node *leftmost(struct node *n) {
  while (n->split != LEAF)
    n = n->first;
  return n;
}
static struct node *next_leaf(struct node *n) {
  struct node *from = n;
  while (from->parent && from->parent->second == from)
    from = from->parent;
  return leftmost(from->parent ? from->parent->second : from);
}
/* Closes the leaf: its sibling takes the parent's place. Returns the leaf to
 * look at, or null if it was the last. */
static struct node *node_close(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  if (parent->first == keep)
    parent->first = NULL;
  else
    parent->second = NULL;
  node_free(parent);
  return leftmost(keep);
}
static struct window *window_new(const char *name, struct pane *pane) {
  struct window *w = must(calloc(1, sizeof *w));
  w->name = copy(name);
  w->root = w->focus = node_leaf(pane);
  return w;
}
static void window_free(struct window *w) {
  node_free(w->root);
  free(w->name);
  free(w);
}
static void session_add(struct session *s, struct window *w) {
  struct window **at = &s->windows, *last = NULL;
  while (*at) {
    last = *at;
    at = &last->next;
  }
  w->prev = last;
  *at = w;
  s->current = w;
}
static void session_remove(struct session *s, struct window *w) {
  struct window *next = w->next, *prev = w->prev;
  if (next)
    next->prev = prev;
  if (prev)
    prev->next = next;
  else
    s->windows = next;
  if (s->current == w)
    s->current = next ? next : prev;
  window_free(w);
}
static struct session *find(struct server *s, const char *name) {
  for (struct session *i = s->sessions; i; i = i->next)
    if (!strcmp(i->name, name))
      return i;
  return NULL;
}
static bool kill_session(struct server *s, const char *name) {
  for (struct session **at = &s->sessions; *at; at = &(*at)->next) {
    struct session *i = *at;
    if (strcmp(i->name, name))
      continue;
    *at = i->next;
    while (i->windows)
      session_remove(i, i->windows);
    free(i->name);
    free(i);
    return true;
  }
  return fail(s, "no session", name);
}
static bool run(struct server *s, const char *command) {
  char *line = copy(command), *save = NULL, *argv[6];
  int argc = 0;
  for (char *t = strtok_r(line, " ", &save); t && argc < 6;
       t = strtok_r(NULL, " ", &save))
    argv[argc++] = t;
  bool ok = false;
  if (argc < 2) {
    ok = fail(s, "what?", command);
    goto done;
  }
  if (!strcmp(argv[0], "new")) {
    if (find(s, argv[1])) {
      ok = fail(s, "duplicate", argv[1]);
      goto done;
    }
    struct session *n = must(calloc(1, sizeof *n));
    n->name = copy(argv[1]);
    session_add(n, window_new(argc > 2 ? argv[2] : "main",
                              pane_new(n->next_pane++, "sh")));
    n->next = s->sessions;
    s->sessions = n;
    ok = true;
    goto done;
  }
  if (!strcmp(argv[0], "kill")) {
    ok = kill_session(s, argv[1]);
    goto done;
  }
  struct session *in = find(s, argv[1]);
  if (!in || !in->current) {
    ok = fail(s, "no session", argv[1]);
    goto done;
  }
  struct window *w = in->current;
  ok = true;
  if (!strcmp(argv[0], "window") && argc > 2)
    session_add(in, window_new(argv[2], pane_new(in->next_pane++, "sh")));
  else if (!strcmp(argv[0], "split") && argc > 2)
    w->focus = node_split(w->focus, argv[2][0] == 'h' ? HORIZONTAL : VERTICAL,
                          pane_new(in->next_pane++, argc > 3 ? argv[3] : "sh"));
  else if (!strcmp(argv[0], "next"))
    w->focus = next_leaf(w->focus);
  else if (!strcmp(argv[0], "send") && argc > 2)
    pane_print(w->focus->pane, argv[2]);
  else if (!strcmp(argv[0], "close")) {
    if (!(w->focus = node_close(w, w->focus)))
      session_remove(in, w);
  } else if (!strcmp(argv[0], "title") && argc > 2) {
    free(w->focus->pane->title);
    w->focus->pane->title = copy(argv[2]);
  } else
    ok = fail(s, "what?", argv[0]);
done:
  free(line);
  return ok;
}
static void show_node(const struct node *n, const struct node *focus) {
  if (n->split == LEAF) {
    printf("%s%d:%s/%zu", n == focus ? "*" : "", n->pane->id, n->pane->title,
           n->pane->nlines);
    return;
  }
  putchar(n->split == HORIZONTAL ? '[' : '{');
  show_node(n->first, focus);
  putchar(' ');
  show_node(n->second, focus);
  putchar(n->split == HORIZONTAL ? ']' : '}');
}
static void show(const struct server *s) {
  for (const struct session *i = s->sessions; i; i = i->next) {
    printf("%s:", i->name);
    for (const struct window *w = i->windows; w; w = w->next) {
      printf(" %s%s=", w == i->current ? ">" : "", w->name);
      show_node(w->root, w->focus);
    }
    printf("\n");
  }
}
int main(void) {
  static const char *const script[] = {
      "new a",        "split a h vi",  "split a v top",  "send a hello",
      "send a again", "send a more",   "next a",         "send a x",
      "title a zsh",  "window a logs", "split a v tail", "new b mail",
      "new a",        "close a",       "close a",        "split a h man",
      "next a",       "next a",        "close a",        "close a",
      "close a",      "close a",       "window b irc",   "split b h",
      "foo b",        "kill c",        "kill a",         "x",
  };
  struct server s = {0};
  for (size_t i = 0; i < sizeof script / sizeof *script; i++) {
    bool ok = run(&s, script[i]);
    printf("%s -> %s\n", script[i], ok ? "ok" : s.error);
    if (i % 4 == 3)
      show(&s);
  }
  show(&s);
  while (s.sessions)
    kill_session(&s, s.sessions->name);
  return 0;
}
