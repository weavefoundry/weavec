// A function of the file that calls one through a pointer: the type of the
// pointer says that it releases nothing of what it is given, if each
// function that it is given shows it (RFC 0061, amendment 96).
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/c.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/c.c --check-prefix=C_C
// RUN: %weavec_cc -O1 -fno-weavec %t/c.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/c.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}-1{{$}}
// C_C: struct ops { int (*start)(struct host *WEAVEC_PRESERVES h, struct plugin *WEAVEC_PRESERVES self); };
// C_C: static int go(struct host *WEAVEC_PRESERVES h, struct plugin *WEAVEC_PRESERVES self) {
//--- c.c
#include <stdio.h>
#include <stdlib.h>
struct host; struct plugin;
struct ops { int (*start)(struct host *h, struct plugin *self); };
struct plugin { const struct ops *ops; int state; void *data; struct plugin *next; };
struct host { struct plugin *plugins; };
static struct plugin *find(struct host *h, int n) {
  for (struct plugin *p = h->plugins; p; p = p->next)
    if (n-- == 0) return p;
  return NULL;
}
static int go(struct host *h, struct plugin *self) {
  (void)h;
  if (self->data) abort();
  self->data = malloc(4);
  return 0;
}
static const struct ops all = {go};
static int start(struct host *h, struct plugin *p) {
  if (p->state) return 0;
  struct plugin *other = find(h, 1);
  if (!other) return -1;
  if (p->ops->start && p->ops->start(h, p) != 0) return -1;
  p->state = 1;
  return 0;
}
static void end(struct host *h) {
  while (h->plugins) { struct plugin *p = h->plugins; h->plugins = p->next; free(p->data); free(p); }
}
int main(void) {
  struct host h = {calloc(1, sizeof *h.plugins)};
  for (struct plugin *p = h.plugins; p; p = p->next) printf("%d\n", start(&h, p));
  if (h.plugins) h.plugins->ops = &all;
  end(&h);
  return 0;
}
