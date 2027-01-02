// A disk's free space: extents in address order that split and join.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct extent {
  unsigned start, len;
  struct extent *prev, *next;
} extent;
typedef struct file {
  char *name;
  extent *parts;
  struct file *next;
} file;
typedef struct {
  extent *free_first, *free_last;
  file *files;
  unsigned size;
} disk;

static void *need(void *p) {
  if (!p) {
    perror("disk");
    exit(1);
  }
  return p;
}
static extent *extent_new(unsigned start, unsigned len) {
  extent *e = need(calloc(1, sizeof *e));
  e->start = start;
  e->len = len;
  return e;
}
static void unlink_extent(disk *d, extent *e) {
  if (e->prev)
    e->prev->next = e->next;
  else
    d->free_first = e->next;
  if (e->next)
    e->next->prev = e->prev;
  else
    d->free_last = e->prev;
  e->prev = e->next = NULL;
}
/* Gives [start, start + len) back, joined with its neighbors. */
static void release(disk *d, unsigned start, unsigned len) {
  extent *after = d->free_first;
  while (after && after->start < start)
    after = after->next;
  extent *before = after ? after->prev : d->free_last;
  if (before && before->start + before->len == start) {
    before->len += len;
    if (after && before->start + before->len == after->start) {
      before->len += after->len;
      unlink_extent(d, after);
      free(after);
    }
    return;
  }
  if (after && start + len == after->start) {
    after->start = start;
    after->len += len;
    return;
  }
  extent *e = extent_new(start, len);
  e->prev = before;
  e->next = after;
  if (before)
    before->next = e;
  else
    d->free_first = e;
  if (after)
    after->prev = e;
  else
    d->free_last = e;
}
static file *lookup(disk *d, const char *name) {
  for (file *f = d->files; f; f = f->next)
    if (!strcmp(f->name, name))
      return f;
  return NULL;
}
static unsigned free_total(const disk *d) {
  unsigned n = 0;
  for (const extent *e = d->free_first; e; e = e->next)
    n += e->len;
  return n;
}
/* Takes `len` blocks, in as many parts as it needs. */
static int grow(disk *d, file *f, unsigned len) {
  if (free_total(d) < len)
    return -1;
  extent **tail = &f->parts;
  while (*tail)
    tail = &(*tail)->next;
  while (len) {
    extent *e = d->free_first;
    if (e->len <= len) {
      unlink_extent(d, e);
      len -= e->len;
      *tail = e;
    } else {
      *tail = extent_new(e->start, len);
      e->start += len;
      e->len -= len;
      len = 0;
    }
    tail = &(*tail)->next;
  }
  return 0;
}
static file *create(disk *d, const char *name, unsigned len) {
  if (lookup(d, name))
    return NULL;
  file *f = need(calloc(1, sizeof *f));
  f->name = need(strdup(name));
  if (grow(d, f, len) < 0) {
    free(f->name);
    free(f);
    return NULL;
  }
  f->next = d->files;
  d->files = f;
  return f;
}
static int erase(disk *d, const char *name) {
  for (file **at = &d->files; *at; at = &(*at)->next) {
    file *f = *at;
    if (strcmp(f->name, name))
      continue;
    *at = f->next;
    while (f->parts) {
      extent *e = f->parts;
      f->parts = e->next;
      release(d, e->start, e->len);
      free(e);
    }
    free(f->name);
    free(f);
    return 1;
  }
  return 0;
}
static void show(const disk *d) {
  printf("free:");
  for (const extent *e = d->free_first; e; e = e->next)
    printf(" [%u,%u)", e->start, e->start + e->len);
  printf("\n");
  for (const file *f = d->files; f; f = f->next) {
    printf("%s:", f->name);
    for (const extent *e = f->parts; e; e = e->next)
      printf(" %u+%u", e->start, e->len);
    printf("\n");
  }
}
static void disk_close(disk *d) {
  while (d->files)
    erase(d, d->files->name);
  while (d->free_first) {
    extent *e = d->free_first;
    unlink_extent(d, e);
    free(e);
  }
}
int main(void) {
  disk d = {.size = 100};
  release(&d, 0, d.size);
  create(&d, "kernel", 20);
  create(&d, "shell", 10);
  create(&d, "notes", 5);
  create(&d, "photos", 40);
  show(&d);
  erase(&d, "shell");
  erase(&d, "photos");
  show(&d);
  create(&d, "movie", 60);
  show(&d);
  printf("%s\n", create(&d, "more", 30) ? "made" : "full");
  file *notes = lookup(&d, "notes");
  if (notes)
    grow(&d, notes, 3);
  show(&d);
  erase(&d, "movie");
  erase(&d, "kernel");
  show(&d);
  disk_close(&d);
  return 0;
}
