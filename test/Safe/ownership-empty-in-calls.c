// RFC 0043 amendment 172: a `static` function that sets an owner of the struct
// it is given needs no test, where each call of it gives one that is null.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct file {
  int fd;
  char *WEAVEC_OWNED path;
};

struct pager {
  struct file *WEAVEC_OWNED file;
  struct file *WEAVEC_OWNED log;
  char *WEAVEC_OWNED name;
  int pages;
};

void file_close(struct file *WEAVEC_OWNED f) {
  if (!f)
    return;
  free(f->path);
  free(f);
}

int file_open(const char *path, struct file *WEAVEC_OWNED *out) {
  struct file *f = malloc(sizeof *f);
  if (!f)
    return 1;
  f->path = strdup(path);
  if (!f->path) {
    free(f);
    return 1;
  }
  f->fd = 1;
  *out = f;
  return 0;
}

void pager_free(struct pager *WEAVEC_OWNED p) {
  if (!p)
    return;
  file_close(p->file);
  file_close(p->log);
  free(p->name);
  free(p);
}

// Its callers make the object just before, or are asked themselves.
static int name_it(struct pager *p, const char *path) {
  p->name = strdup(path);
  return p->name ? 0 : 1;
}

static int open_files(struct pager *p, const char *path) {
  int rc = file_open(path, &p->file);
  if (rc)
    return rc;
  rc = file_open(path, &p->log);
  if (rc)
    return rc;
  return name_it(p, path);
}

struct pager *WEAVEC_OWNED pager_open(const char *path) {
  struct pager *p = calloc(1, sizeof *p);
  if (!p)
    return NULL;
  if (open_files(p, path) != 0) {
    pager_free(p);
    return NULL;
  }
  return p;
}

int pager_check(const char *path) {
  struct pager p = {.pages = 1};
  int rc = open_files(&p, path);
  file_close(p.file);
  file_close(p.log);
  free(p.name);
  return rc;
}

// One call gives an object that has a name.
static void rename_it(struct pager *p, const char *name) {
  p->name = strdup(name); // expected-error {{'p->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
}
struct pager *WEAVEC_OWNED pager_named(const char *name) {
  struct pager *p = calloc(1, sizeof *p);
  if (!p)
    return NULL;
  rename_it(p, name);
  rename_it(p, "again");
  return p;
}

// The second store is the function's own mistake.
static void twice(struct pager *p, const char *name) {
  p->name = strdup(name);
  p->name = strdup("again"); // expected-error {{'p->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
}
static void each(struct pager *p, const char *name) {
  for (int i = 0; i < 2; ++i)
    p->name = strdup(name); // expected-error {{'p->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
}
void both(const char *name) {
  struct pager p = {0};
  twice(&p, name);
  free(p.name);
  struct pager q = {0};
  each(&q, name);
  free(q.name);
}

// Nothing says what a caller elsewhere gives.
void pager_rename(struct pager *p, const char *name) {
  p->name = strdup(name); // expected-error {{'p->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
}
static void through_pointer(struct pager *p, const char *name) {
  p->name = strdup(name); // expected-error {{'p->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
}
void (*const table[])(struct pager *, const char *) = {through_pointer};

// The call of itself gives one that it has filled.
static void again(struct pager *p, int n) {
  p->name = strdup("x"); // expected-error {{'p->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  if (n > 0)
    again(p, n - 1);
}
void starts_again(void) {
  struct pager *p = calloc(1, sizeof *p);
  if (!p)
    return;
  again(p, 3);
  pager_free(p);
}

// The object in a list may have one.
struct list {
  struct pager *WEAVEC_OWNED all;
  int n;
};
static void fill(struct pager *p) {
  p->name = strdup("x"); // expected-error {{'p->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
}
void fill_first(struct list *l) {
  if (l->all)
    fill(l->all);
}

// RFC 0043 amendment 173: a share that a call gives up releases nothing that
// another share holds.
struct page {
  unsigned WEAVEC_REFCOUNT shares;
  unsigned char *WEAVEC_OWNED data;
  unsigned char *WEAVEC_OWNED undo;
  struct page *WEAVEC_OWNED next;
};
struct cache {
  struct page *WEAVEC_OWNED first;
};
void unpin(struct page *WEAVEC_OWNED p) {
  if (!p || --p->shares > 0)
    return;
  free(p->data);
  free(p->undo);
  free(p);
}
int get(struct cache *c, struct page *WEAVEC_OWNED *out) {
  struct page *p = c->first;
  if (!p)
    return 1;
  p->shares++;
  *out = p;
  return 0;
}
int modify(struct page *p, size_t size) {
  if (!p->undo) {
    p->undo = calloc(1, size);
    if (!p->undo)
      return 1;
  }
  return 0;
}
int store(struct cache *c) {
  struct page *page;
  int rc = get(c, &page);
  if (rc)
    return rc;
  rc = modify(page, 100);
  unpin(page);
  return rc;
}
