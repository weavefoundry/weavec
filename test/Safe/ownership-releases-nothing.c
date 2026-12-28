// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0043, amendment 202: a function that is given an object and what owns it,
// and releases nothing.
#include <stdlib.h>
#include <weavec.h>

struct names {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(room) text;
  size_t room;
};
struct file {
  struct file *WEAVEC_OWNED next;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
  int used;
};
struct linker {
  struct names names;
  struct file *WEAVEC_OWNED files, *last;
  struct file *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(room) table;
  size_t count, room;
};
void intern(struct names *WEAVEC_PRESERVES t,
            const char *WEAVEC_NULL_TERMINATED text);
void add(struct linker *ld, const char *WEAVEC_NULL_TERMINATED text);

static struct file *file_new(struct linker *ld,
                             char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name) {
  struct file *f = calloc(1, sizeof *f);
  if (!f)
    abort();
  f->name = name;
  if (ld->last)
    ld->last->next = f;
  else
    ld->files = f;
  ld->last = f;
  return f;
}

static void groups(struct linker *ld, struct file *file) {
  intern(&ld->names, file->name);
  file->used++;
}
void add_groups(struct linker *ld,
                char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name) {
  struct file *f = file_new(ld, name);
  groups(ld, f);
  f->used++;
}

// It reads the owners, and releases none.
static int total(struct linker *ld, struct file *file) {
  int all = file->used;
  for (struct file *f = ld->files; f; f = f->next)
    all += f->used;
  ld->count++;
  return all;
}
int count(struct linker *ld) {
  int all = 0;
  for (struct file *f = ld->files; f; f = f->next)
    all += total(ld, f);
  return all;
}

// It releases one.
static void drop(struct linker *ld, struct file *file) {
  struct file *f = ld->files;
  if (f) {
    ld->files = f->next;
    if (ld->last == f)
      ld->last = NULL;
    free(f->name);
    free(f);
  }
  file->used++;
}
void drop_each(struct linker *ld,
               char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name) {
  struct file *f = file_new(ld, name);
// expected-error@+1 {{'f' and 'ld' overlap, and 'drop' may change owners through argument 1 [weavec-safe:call-alias]}}
  drop(ld, f); // bad
}

// It replaces the text.
static void rename_to(struct linker *ld, struct file *file) {
  char *text = calloc(4, 1);
  if (!text)
    abort();
  if (ld->files) {
    free(ld->files->name);
    ld->files->name = text;
  } else {
    free(text);
  }
  file->used++;
}
int renamed(struct linker *ld, char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name) {
  struct file *f = file_new(ld, name);
  rename_to(ld, f);
  return f->used;
}

// Another file's function may.
static void deeper(struct linker *ld, const struct file *file) {
  if (file->used)
    add(ld, "x");
}
static void deep(struct linker *ld, struct file *file) {
  deeper(ld, file);
  file->used++;
}
void add_deep(struct linker *ld,
              char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name) {
  struct file *f = file_new(ld, name);
// expected-error@+1 {{'f' and 'ld' overlap, and 'deep' may change owners through argument 1 [weavec-safe:call-alias]}}
  deep(ld, f); // bad
}

// The table of pointers may move.
void grow(struct linker *WEAVEC_PRESERVES ld);
static void push(struct linker *ld, struct file *WEAVEC_OWNED *slot) {
  grow(ld);
  if (*slot)
    (*slot)->used++;
}
void push_first(struct linker *ld) {
  if (ld->room > 0)
// expected-error@+1 {{'ld' and '&ld->table[0]' overlap, and 'push' may change owners through argument 2 [weavec-safe:call-alias]}}
    push(ld, &ld->table[0]); // bad
}
static void swap_in(struct linker *ld, struct file *file) {
  grow(ld);
  file->used++;
}
void swap_first(struct linker *ld) {
  if (ld->room > 0 && ld->table[0])
    swap_in(ld, ld->table[0]);
}
