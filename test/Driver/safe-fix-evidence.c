// What `weavec fix` writes about a member's tag, a release and a bound follows
// everything that the file shows, not only the first use that it meets.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix when.c -- -fweavec-safe | FileCheck %s
// RUN: FileCheck %s --check-prefix=WHEN < %t/when.c
// RUN: cd %t && %weavec_cc -fweavec-safe when.c -o when && ./when | FileCheck %s --check-prefix=RAN
// RUN: cd %t && %weavec fix release.c -- -fweavec-safe || true
// RUN: FileCheck %s --check-prefix=RELEASE < %t/release.c
// RUN: cd %t && %weavec fix wrapper.c -- -fweavec-safe || true
// RUN: FileCheck %s --check-prefix=WRAPPER < %t/wrapper.c
// RUN: cp %t/count.c %t/count.before
// RUN: cd %t && %weavec fix count.c -- -fweavec-safe || true
// RUN: grep 'left == 0' %t/count.c
// RUN: cd %t && %weavec fix --bounds=likely bytes.c -- -fweavec-safe
// RUN: FileCheck %s --check-prefix=BYTES < %t/bytes.c
// RUN: cd %t && %weavec fix --bounds=likely arguments.c -- -fweavec-safe
// RUN: FileCheck %s --check-prefix=ARGUMENTS < %t/arguments.c

// RFC 0061 amendment 51: a use after the tag was stored says a tag too.
// CHECK: 0 after
// WHEN: struct list list WEAVEC_WHEN(KIND_LIST, KIND_ITEM);
// RAN: 4
// Amendment 52: a member that the program releases with a function of its own
// gets no `free`; one that it releases with a wrapper gets the wrapper.
// RELEASE-NOT: free(
// RELEASE: p->text = detach(b);
// RELEASE-NOT: free(
// WRAPPER: xfree(p->text);
// WRAPPER-NEXT: p->text = detach(b);
// RFC 0056 amendment 72: a byte compared with 0 is no string, unless the
// comparison ends a loop, and a count may stand before its pointer.
// BYTES-NOT: WEAVEC_NULL_TERMINATED
// ARGUMENTS: static int command(int argc, char *{{.*}}WEAVEC_COUNTED_BY(argc)

//--- when.c
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
enum { KIND_TEXT, KIND_LIST, KIND_ITEM };
struct list { int start, padding; };
struct node {
  int kind;
  union {
    struct list list;
    char *WEAVEC_OWNED text;
  } as;
};
static void set_item(struct node *n) {
  n->kind = KIND_ITEM;
  n->as.list.start = 1;
}
static int width(struct node *n) {
  if (n->kind == KIND_LIST) return n->as.list.start;
  return 0;
}
static void done(struct node *n) {
  if (n->kind == KIND_TEXT) free(n->as.text);
}
int main(void) {
  struct node n = {KIND_LIST, {{4, 2}}};
  int w = width(&n);
  set_item(&n);
  done(&n);
  printf("%d\n", w);
  return 0;
}

//--- release.c
#include <stdlib.h>
#include <weavec.h>
struct mem {
  void *WEAVEC_OWNED (*alloc)(size_t);
  void (*release)(void *WEAVEC_OWNED);
};
struct buf { struct mem *mem; char *WEAVEC_OWNED ptr; };
struct page { struct mem *mem; char *WEAVEC_OWNED text; };
static char *WEAVEC_OWNED detach(struct buf *b) {
  char *p = b->ptr;
  b->ptr = NULL;
  return p;
}
void page_set(struct page *p, struct buf *b) {
  if (!p->mem) return;
  p->text = detach(b);
}
void page_done(struct page *p) {
  p->mem->release(p->text);
  p->text = NULL;
}

//--- wrapper.c
#include <stdlib.h>
#include <weavec.h>
struct mem {
  void *WEAVEC_OWNED (*alloc)(size_t);
  void (*release)(void *WEAVEC_OWNED);
};
static void xfree(void *WEAVEC_OWNED p) { free(p); }
struct buf { struct mem *mem; char *WEAVEC_OWNED ptr; };
struct page { struct mem *mem; char *WEAVEC_OWNED text; };
static char *WEAVEC_OWNED detach(struct buf *b) {
  char *p = b->ptr;
  b->ptr = NULL;
  return p;
}
void page_set(struct page *p, struct buf *b) {
  if (!p->mem) return;
  p->text = detach(b);
}
void page_done(struct page *p) {
  xfree(p->text);
  p->text = NULL;
}

//--- count.c
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct d { int len; struct d *next; };
static struct d *WEAVEC_OWNED use(struct d *WEAVEC_OWNED d, int n) {
  int left = d->len;
  struct d *next;
  left -= n;
  if (left == 0) {
    next = d->next;
    d = next;
  }
  return d;
}
int main(void) {
  struct d *a = calloc(1, sizeof *a), *b = calloc(1, sizeof *b);
  if (!a || !b) abort();
  a->len = 3;
  a->next = b;
  b->len = 4;
  a = use(a, 3);
  printf("%d\n", a->len);
  free(a);
  return 0;
}

//--- bytes.c
#include <stdint.h>
#include <stdio.h>
#include <weavec.h>
struct sprite { uint8_t x, flags; };
static void draw(const struct sprite *s, const uint8_t *colors, uint8_t *out) {
  for (int column = 0; column < 8; column++) {
    int x = s->x + column;
    if (x >= 160)
      continue;
    if ((s->flags & 0x80) && colors[x] != 0)
      out[x] = colors[x];
    else
      out[x] = 3;
  }
}
int main(void) {
  uint8_t colors[160] = {0}, out[160] = {0};
  colors[1] = 1; /* and colors[0] is 0 */
  struct sprite s = {0, 0x80};
  draw(&s, colors, out);
  printf("%d %d\n", out[0], out[1]);
}

//--- arguments.c
#include <stdio.h>
#include <weavec.h>
static int command(int argc, char **argv) {
  if (argc < 2 || argc > 5)
    return 1;
  printf("%s\n", argv[1]);
  if (argc > 2)
    printf("%s\n", argv[2]);
  if (argc > 3)
    printf("%s\n", argv[3]);
  if (argc > 4)
    printf("%s\n", argv[4]);
  return 0;
}
int main(int argc, char **argv) { return command(argc, argv); }
