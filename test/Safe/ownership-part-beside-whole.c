// RFC 0043 amendment 217: a function that is given an object and a part of what
// it owns may change what the part owns, as long as it reaches that only
// through the part: nothing is read of it through the whole before or after.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct piece {
  size_t start;
};
struct section {
  struct piece *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) pieces;
  size_t n;
  char *WEAVEC_OWNED label;
};
struct file {
  struct file *WEAVEC_OWNED next;
  struct section *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) sections;
  size_t n;
};
struct linker {
  struct file *WEAVEC_OWNED files;
  char *WEAVEC_OWNED log;
  size_t count;
  char *WEAVEC_OWNED spare;
  const char *seen;
};
void touch(struct linker *ld);
int look(const struct linker *ld);
struct piece *find_piece(const struct linker *ld WEAVEC_LIFETIMEBOUND);
struct piece *peek(struct linker *WEAVEC_PRESERVES ld WEAVEC_LIFETIMEBOUND);
struct section *find_section(struct linker *ld);

/* Right: each changes the part only through its parameter. */
static void g1(struct linker *ld, struct section *s) {
  ld->count++;
  free(s->label);
  s->label = strdup("x");
}
void c1(struct linker *ld) {
  for (struct file *f = ld->files; f; f = f->next)
    for (size_t i = 0; i < f->n; i++)
      g1(ld, &f->sections[i]);
}
static void g2(struct linker *ld, struct section *s) {
  free(ld->log);
  ld->log = strdup("log");
  free(s->label);
  s->label = NULL;
  if (s->label)
    puts(s->label);
}
void c2(struct linker *ld) {
  struct file *f = ld->files;
  if (f && f->n) {
    struct section *s = &f->sections[0];
    g2(ld, s);
  }
}
static void grow(struct linker *ld, struct section *s) {
  struct piece *more = realloc(s->pieces, (s->n + 1) * sizeof *more);
  if (!more)
    return;
  more[s->n] = (struct piece){0};
  s->pieces = more;
  s->n++;
  ld->count++;
}
void c3(struct linker *ld) {
  struct file *f = ld->files;
  if (f && f->n) {
    struct section *s = &f->sections[0];
    grow(ld, s);
    grow(ld, s);
  }
}

/* Wrong: something of the part is read through the whole, or given up. */
static size_t wrong11(struct linker *ld, struct section *s) {
  struct piece *p = ld->files && ld->files->n && ld->files->sections[0].n
                        ? &ld->files->sections[0].pieces[0]
                        : NULL;
  free(s->pieces);
  s->pieces = NULL;
  s->n = 0;
  return p ? p->start : 0;
}
size_t calls11(struct linker *ld) {
  struct file *f = ld->files;
  if (f && f->n) {
    struct section *s = &f->sections[0];
// expected-error@+1 {{'ld' and 's' overlap, and 'wrong11' may change owners through argument 2 [weavec-safe:call-alias]}}
    return wrong11(ld, s);
  }
  return 0;
}
static size_t wrong12(struct linker *ld, struct section *s) {
  struct piece *p = find_piece(ld);
  free(s->pieces);
  s->pieces = NULL;
  s->n = 0;
  return p ? p->start : 0;
}
size_t calls12(struct linker *ld) {
  struct file *f = ld->files;
  if (f && f->n) {
    struct section *s = &f->sections[0];
// expected-error@+1 {{'ld' and 's' overlap, and 'wrong12' may change owners through argument 2 [weavec-safe:call-alias]}}
    return wrong12(ld, s);
  }
  return 0;
}
static size_t wrong13(struct linker *ld, struct section *s) {
  free(s->pieces);
  size_t n = (size_t)look(ld);
  s->pieces = NULL;
  s->n = 0;
  return n;
}
size_t calls13(struct linker *ld) {
  struct file *f = ld->files;
  if (f && f->n) {
    struct section *s = &f->sections[0];
// expected-error@+1 {{'ld' and 's' overlap, and 'wrong13' may change owners through argument 2 [weavec-safe:call-alias]}}
    return wrong13(ld, s);
  }
  return 0;
}
static void drop_files(struct file *WEAVEC_OWNED f) {
  while (f) {
    struct file *next = f->next;
    for (size_t i = 0; i < f->n; i++) {
      free(f->sections[i].pieces);
      free(f->sections[i].label);
    }
    free(f->sections);
    free(f);
    f = next;
  }
}
static size_t wrong14(struct linker *ld, struct section *s) {
  drop_files(ld->files);
  ld->files = NULL;
  return s->n;
}
size_t calls14(struct linker *ld) {
  struct file *f = ld->files;
  if (f && f->n) {
    struct section *s = &f->sections[0];
// expected-error@+1 {{'s' and 'ld' overlap, and 'wrong14' may change owners through argument 1 [weavec-safe:call-alias]}}
    return wrong14(ld, s);
  }
  return 0;
}
static size_t wrong15(struct linker *ld, struct section *s) {
  touch(ld);
  return s->n;
}
size_t calls15(struct linker *ld) {
  struct file *f = ld->files;
  if (f && f->n) {
    struct section *s = &f->sections[0];
// expected-error@+1 {{'s' and 'ld' overlap, and 'wrong15' may change owners through argument 1 [weavec-safe:call-alias]}}
    return wrong15(ld, s);
  }
  return 0;
}
// Right: nothing is kept across what it releases (amendment 261).
static size_t also16(struct linker *ld, struct section *s) {
  struct piece *p = s->pieces;
  if (ld->files && ld->files->n) {
    free(ld->files->sections[0].label);
    ld->files->sections[0].label = NULL;
  }
  char *l = s->label;
  free(s->label);
  s->label = NULL;
  return p != NULL && l != NULL;
}
size_t calls16(struct linker *ld) {
  struct file *f = ld->files;
  if (f && f->n) {
    struct section *s = &f->sections[0];
    return also16(ld, s);
  }
  return 0;
}
static size_t wrong17(struct linker *ld, struct section *s) {
  struct section *other = find_section(ld);
  char *l = other->label;
  free(s->label);
  s->label = NULL;
  return l ? strlen(l) : 0;
}
size_t calls17(struct linker *ld) {
  struct file *f = ld->files;
  if (f && f->n) {
    struct section *s = &f->sections[0];
// expected-error@+1 {{'s' and 'ld' overlap, and 'wrong17' may change owners through argument 1 [weavec-safe:call-alias]}}
    return wrong17(ld, s);
  }
  return 0;
}
static size_t wrong18(struct linker *ld, struct section *s) {
  struct piece *p = peek(ld);
  free(s->pieces);
  s->pieces = NULL;
  s->n = 0;
  return p ? p->start : 0;
}
size_t calls18(struct linker *ld) {
  struct file *f = ld->files;
  if (f && f->n) {
    struct section *s = &f->sections[0];
// expected-error@+1 {{'s' and 'ld' overlap, and 'wrong18' may change owners through argument 1 [weavec-safe:call-alias]}}
    return wrong18(ld, s);
  }
  return 0;
}
static size_t len(const struct section *s) {
  return s->label ? strlen(s->label) : 0;
}
static size_t wrong19(struct linker *ld, struct section *s) {
  free(s->label);
  size_t n = ld->files && ld->files->n ? len(&ld->files->sections[0]) : 0;
  s->label = NULL;
  return n;
}
size_t calls19(struct linker *ld) {
  struct file *f = ld->files;
  if (f && f->n) {
    struct section *s = &f->sections[0];
// expected-error@+1 {{'ld' and 's' overlap, and 'wrong19' may change owners through argument 2 [weavec-safe:call-alias]}}
    return wrong19(ld, s);
  }
  return 0;
}
static size_t wrong110(struct linker *ld, struct section *s) {
  struct section *other = &ld->files->sections[0];
  struct section *t = s;
  t = other;
  char *l = t->label;
  free(s->label);
  s->label = NULL;
  return l ? strlen(l) : 0;
}
size_t calls110(struct linker *ld) {
  struct file *f = ld->files;
  if (f && f->n) {
    struct section *s = &f->sections[0];
// expected-error@+1 {{'ld' and 's' overlap, and 'wrong110' may change owners through argument 2 [weavec-safe:call-alias]}}
    return wrong110(ld, s);
  }
  return 0;
}
static void wrong112(struct linker *ld, struct section *s) {
  char **slot = &ld->files->sections[0].label;
  free(s->label);
  s->label = NULL;
  if (*slot)
    puts(*slot);
}
void calls112(struct linker *ld) {
  struct file *f = ld->files;
  if (f && f->n) {
    struct section *s = &f->sections[0];
// expected-error@+1 {{'ld' and 's' overlap, and 'wrong112' may change owners through argument 2 [weavec-safe:call-alias]}}
    wrong112(ld, s);
  }
}

struct view {
  const char *WEAVEC_BORROWED text;
  size_t n;
};
void get_label(const struct linker *WEAVEC_KEPT_BY(out) ld,
               const char *WEAVEC_BORROWED *out);
struct view label_view(const struct linker *ld WEAVEC_LIFETIMEBOUND);
const char *label_of(const struct linker *ld WEAVEC_LIFETIMEBOUND);
struct section *some(struct linker *WEAVEC_PRESERVES ld WEAVEC_LIFETIMEBOUND);
void show(const struct section *s);
typedef void visit(struct linker *ld);
#define CALL(f)                                                                \
  struct file *f0 = ld->files;                                                 \
  if (f0 && f0->n) {                                                           \
    struct section *s = &f0->sections[0];                                      \
    f(ld, s);                                                                  \
  }

static void wrong21(struct linker *ld, struct section *s) {
  const char *p = NULL;
  get_label(ld, &p);
  free(s->label);
  s->label = NULL;
  if (p)
    puts(p);
}
void calls21(struct linker *ld) {
// expected-error@+1 {{'ld' and 's' overlap, and 'wrong21' may change owners through argument 2 [weavec-safe:call-alias]}}
  CALL(wrong21)
}
static void wrong22(struct linker *ld, struct section *s) {
  struct view p = label_view(ld);
  free(s->label);
  s->label = NULL;
  if (p.text)
    puts(p.text);
}
void calls22(struct linker *ld) {
// expected-error@+1 {{'ld' and 's' overlap, and 'wrong22' may change owners through argument 2 [weavec-safe:call-alias]}}
  CALL(wrong22)
}
static void wrong23(struct linker *ld, struct section *s) {
  const char *p = label_of(ld);
  free(s->label);
  s->label = NULL;
  if (p)
    puts(p);
}
void calls23(struct linker *ld) {
// expected-error@+1 {{'ld' and 's' overlap, and 'wrong23' may change owners through argument 2 [weavec-safe:call-alias]}}
  CALL(wrong23)
}
static void help(struct section *a, struct section *b) {
  const char *p = b->label;
  free(a->label);
  a->label = NULL;
  if (p)
    puts(p);
}
static void wrong24(struct linker *ld, struct section *s) {
  help(s, &ld->files->sections[0]);
}
void calls24(struct linker *ld) {
// expected-error@+1 {{'ld' and 's' overlap, and 'wrong24' may change owners through argument 2 [weavec-safe:call-alias]}}
  CALL(wrong24)
}
static void wrong25(struct linker *ld, struct section *s) {
  struct section *t = some(ld);
  const char *p = t->label;
  free(s->label);
  s->label = NULL;
  if (p)
    puts(p);
}
void calls25(struct linker *ld) {
// expected-error@+1 {{'s' and 'ld' overlap, and 'wrong25' may change owners through argument 1 [weavec-safe:call-alias]}}
  CALL(wrong25)
}
static void wrong27(struct linker *ld, struct section *s) {
  free(s->label);
  show(&ld->files->sections[0]);
  s->label = NULL;
}
void calls27(struct linker *ld) {
// expected-error@+1 {{'ld' and 's' overlap, and 'wrong27' may change owners through argument 2 [weavec-safe:call-alias]}}
  CALL(wrong27)
}
// Right: nothing is kept across what it releases (amendment 261).
static void also28(struct linker *ld, struct section *s, visit *v) {
  free(s->label);
  s->label = NULL;
  v(ld);
}
void calls28(struct linker *ld, visit *v) {
  struct file *f = ld->files;
  if (f && f->n) {
    struct section *s = &f->sections[0];
    also28(ld, s, v);
  }
}
static void wrong29(struct linker *ld, struct section *s) {
  free(s->label);
  s->label = ld->spare;
  ld->spare = NULL;
}
void calls29(struct linker *ld) {
  CALL(wrong29)
}
static void wrong210(struct linker *ld, struct section *s) {
  free(ld->spare);
  ld->spare = s->label;
  s->label = NULL;
}
void calls210(struct linker *ld) {
  CALL(wrong210)
}
static void wrong211(struct linker *ld, struct section *s) {
  struct section *t = &ld->files->sections[0];
  const char *const *w = (const char *const *)&t->label;
  free(s->label);
  s->label = NULL;
  if (*w)
    puts(*w);
}
void calls211(struct linker *ld) {
// expected-error@+1 {{'ld' and 's' overlap, and 'wrong211' may change owners through argument 2 [weavec-safe:call-alias]}}
  CALL(wrong211)
}
static void wrong212(struct linker *ld, struct section *s) {
  ld->seen = s->label;
  free(s->label);
  s->label = NULL;
}
void calls212(struct linker *ld) {
  CALL(wrong212)
}
static const char *first(struct linker *ld) {
  return ld->files && ld->files->n ? ld->files->sections[0].label : NULL;
}
static void wrong214(struct linker *ld, struct section *s) {
  const char *p = first(ld);
  free(s->label);
  s->label = NULL;
  if (p)
    puts(p);
}
void calls214(struct linker *ld) {
// expected-error@+1 {{'ld' and 's' overlap, and 'wrong214' may change owners through argument 2 [weavec-safe:call-alias]}}
  CALL(wrong214)
}
