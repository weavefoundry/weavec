// Pages that versions share by counts, and commands that are undone, in
// groups
// RUN: %convert %s
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PAGE = 16 };
typedef struct page {
  unsigned refs;
  uint8_t data[PAGE];
} page;
typedef struct store {
  page **pages;
  size_t n, cap, size;
} store;
typedef struct command {
  enum { WRITE, APPEND, TRUNCATE, GROUP } kind;
  size_t at;
  uint8_t *before, *after;
  size_t before_len, after_len;
  struct command *children;
  struct command *next;
} command;
typedef struct doc {
  store now;
  command *done, *undone;
  command *group;
  int edits;
} doc;

static int pages_live;

static void *must(void *p) {
  if (!p) {
    fputs("out of memory\n", stderr);
    exit(3);
  }
  return p;
}
static page *page_new(void) {
  page *p = must(calloc(1, sizeof *p));
  p->refs = 1;
  pages_live++;
  return p;
}
static void page_drop(page *p) {
  if (p && --p->refs == 0) {
    pages_live--;
    free(p);
  }
}
static page *page_share(page *p) {
  p->refs++;
  return p;
}

static void store_clear(store *s) {
  for (size_t i = 0; i < s->n; i++)
    page_drop(s->pages[i]);
  free(s->pages);
  *s = (store){0};
}
static store store_snapshot(const store *s) {
  store copy = {.n = s->n, .cap = s->n, .size = s->size};
  copy.pages = s->n ? must(malloc(s->n * sizeof *copy.pages)) : NULL;
  for (size_t i = 0; i < s->n; i++)
    copy.pages[i] = page_share(s->pages[i]);
  return copy;
}
static uint8_t *store_writable(store *s, size_t i) {
  page *p = s->pages[i];
  if (p->refs > 1) {
    page *own = page_new();
    memcpy(own->data, p->data, PAGE);
    page_drop(p);
    s->pages[i] = own;
  }
  return s->pages[i]->data;
}
static void store_resize(store *s, size_t size) {
  size_t n = (size + PAGE - 1) / PAGE;
  while (s->n > n)
    page_drop(s->pages[--s->n]);
  if (n > s->cap) {
    s->pages = must(realloc(s->pages, 2 * n * sizeof *s->pages));
    s->cap = 2 * n;
  }
  while (s->n < n)
    s->pages[s->n++] = page_new();
  if (size < s->size && size % PAGE)
    memset(store_writable(s, size / PAGE) + size % PAGE, 0, PAGE - size % PAGE);
  s->size = size;
}
static void store_write(store *s, size_t at, const uint8_t *from, size_t len) {
  while (len) {
    size_t off = at % PAGE, k = PAGE - off < len ? PAGE - off : len;
    memcpy(store_writable(s, at / PAGE) + off, from, k);
    at += k;
    from += k;
    len -= k;
  }
}
static void store_read(const store *s, size_t at, uint8_t *to, size_t len) {
  for (size_t i = 0; i < len; i++)
    to[i] = s->pages[(at + i) / PAGE]->data[(at + i) % PAGE];
}

static uint8_t *bytes_of(const void *from, size_t n) {
  uint8_t *p = must(malloc(n ? n : 1));
  if (n)
    memcpy(p, from, n);
  return p;
}
static void command_free(command *c) {
  while (c) {
    command *next = c->next;
    command_free(c->children);
    free(c->before);
    free(c->after);
    free(c);
    c = next;
  }
}
static void apply(store *s, const command *c, bool forward) {
  switch (c->kind) {
  case WRITE:
    store_write(s, c->at, forward ? c->after : c->before,
                forward ? c->after_len : c->before_len);
    break;
  case APPEND:
    if (forward) {
      store_resize(s, c->at + c->after_len);
      store_write(s, c->at, c->after, c->after_len);
    } else {
      store_resize(s, c->at);
    }
    break;
  case TRUNCATE:
    if (forward) {
      store_resize(s, c->at);
    } else {
      store_resize(s, c->at + c->before_len);
      store_write(s, c->at, c->before, c->before_len);
    }
    break;
  case GROUP:
    /* The children are in reverse order: undoing goes along, redoing back. */
    if (forward) {
      size_t n = 0;
      for (const command *k = c->children; k; k = k->next)
        n++;
      const command **all = must(malloc((n ? n : 1) * sizeof *all));
      size_t i = n;
      for (const command *k = c->children; k; k = k->next)
        all[--i] = k;
      for (i = 0; i < n; i++)
        apply(s, all[i], true);
      free(all);
    } else {
      for (const command *k = c->children; k; k = k->next)
        apply(s, k, false);
    }
    break;
  }
}
static void perform(doc *d, command *c) {
  apply(&d->now, c, true);
  d->edits++;
  command_free(d->undone);
  d->undone = NULL;
  command **to = d->group ? &d->group->children : &d->done;
  c->next = *to;
  *to = c;
}
static void doc_write(doc *d, size_t at, const char *text) {
  size_t n = strlen(text);
  if (at > d->now.size)
    return;
  size_t over = at + n > d->now.size ? d->now.size - at : n;
  if (over) {
    command *c = must(calloc(1, sizeof *c));
    c->kind = WRITE;
    c->at = at;
    c->before = must(malloc(over));
    store_read(&d->now, at, c->before, over);
    c->before_len = c->after_len = over;
    c->after = bytes_of(text, over);
    perform(d, c);
  }
  if (over < n) {
    command *c = must(calloc(1, sizeof *c));
    c->kind = APPEND;
    c->at = d->now.size;
    c->after = bytes_of(text + over, n - over);
    c->after_len = n - over;
    perform(d, c);
  }
}
static void doc_truncate(doc *d, size_t size) {
  if (size >= d->now.size)
    return;
  command *c = must(calloc(1, sizeof *c));
  c->kind = TRUNCATE;
  c->at = size;
  c->before_len = d->now.size - size;
  c->before = must(malloc(c->before_len));
  store_read(&d->now, size, c->before, c->before_len);
  perform(d, c);
}
static void group_begin(doc *d) {
  if (d->group)
    return;
  d->group = must(calloc(1, sizeof *d->group));
  d->group->kind = GROUP;
}
static void group_end(doc *d) {
  command *g = d->group;
  if (!g)
    return;
  d->group = NULL;
  if (!g->children) {
    command_free(g);
    return;
  }
  g->next = d->done;
  d->done = g;
}
static bool move_one(doc *d, command **from, command **to, bool forward) {
  command *c = *from;
  if (!c || d->group)
    return false;
  *from = c->next;
  apply(&d->now, c, forward);
  c->next = *to;
  *to = c;
  return true;
}
static bool undo(doc *d) { return move_one(d, &d->done, &d->undone, false); }
static bool redo(doc *d) { return move_one(d, &d->undone, &d->done, true); }

static void doc_close(doc *d) {
  group_end(d);
  command_free(d->done);
  command_free(d->undone);
  d->done = d->undone = NULL;
  store_clear(&d->now);
}
static long find(const store *s, const char *what) {
  size_t n = strlen(what);
  uint8_t *window = must(malloc(n + 1));
  long found = -1;
  for (size_t at = 0; found < 0 && at + n <= s->size; at++) {
    store_read(s, at, window, n);
    if (memcmp(window, what, n) == 0)
      found = (long)at;
  }
  free(window);
  return found;
}
static void show(const char *title, const store *s) {
  char *text = must(malloc(s->size + 1));
  store_read(s, 0, (uint8_t *)text, s->size);
  text[s->size] = '\0';
  printf("%s [%zu] %s\n", title, s->size, text);
  free(text);
}
static int differing(const store *a, const store *b) {
  int n = 0;
  size_t most = a->n > b->n ? a->n : b->n;
  for (size_t i = 0; i < most; i++) {
    const page *x = i < a->n ? a->pages[i] : NULL,
               *y = i < b->n ? b->pages[i] : NULL;
    n += x != y && (!x || !y || memcmp(x->data, y->data, PAGE) != 0);
  }
  return n;
}

int main(void) {
  doc d = {0};
  doc_write(&d, 0, "the quick brown fox jumps over the lazy dog, twice a day");
  store first = store_snapshot(&d.now);
  show("first", &first);
  group_begin(&d);
  doc_write(&d, 4, "slow!");
  doc_write(&d, 40, "cat and everything else that was in its way");
  group_end(&d);
  show("grouped", &d.now);
  printf("differ in %d pages, %d live, cat at %ld, cow at %ld\n",
         differing(&first, &d.now), pages_live, find(&d.now, "cat"),
         find(&d.now, "cow"));
  doc_truncate(&d, 20);
  show("cut", &d.now);
  while (undo(&d))
    show("undo", &d.now);
  redo(&d);
  redo(&d);
  show("redone", &d.now);
  doc_write(&d, 0, "THE");
  printf("redo %s\n", redo(&d) ? "more" : "none");
  store second = store_snapshot(&d.now);
  undo(&d);
  printf("differ in %d pages, %d edits\n", differing(&second, &d.now), d.edits);
  store_clear(&second);
  store_clear(&first);
  doc_close(&d);
  printf("%d live\n", pages_live);
  return 0;
}
