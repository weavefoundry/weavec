// RFC 0063 §5: the fixer writes with which results a function takes a block,
// on each of its declarations, and leaves its callers' releases alone; and
// `realloc`, given to a pointer to a function, takes its block if it returns
// one.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix list.c main.c -- | FileCheck %s
// RUN: FileCheck %s --check-prefix=HEADER < %t/list.h
// RUN: FileCheck %s --check-prefix=LIST < %t/list.c
// RUN: FileCheck %s --check-prefix=MAIN < %t/main.c
// RUN: cd %t && %weavec_cc list.c main.c -o x && ./x | FileCheck %s --check-prefix=RAN
// RUN: cd %t && %weavec fix hooks.c -- | FileCheck %s
// RUN: FileCheck %s --check-prefix=HOOKS < %t/hooks.c
// RUN: cd %t && %weavec_cc hooks.c -o y && ./y
// A function whose callers forget the block where it fails is to release it;
// one that nothing here calls keeps what it does, and says so.
// RUN: cd %t && %weavec fix push.c use.c -- | FileCheck %s --check-prefix=FORGOT
// RUN: FileCheck %s --check-prefix=PUSH < %t/push.c
// RUN: cd %t && %weavec fix alone.c -- | FileCheck %s
// RUN: FileCheck %s --check-prefix=ALONE < %t/alone.c
// CHECK: 0 after
// HEADER: enum status list_add(struct list *l, struct item *WEAVEC_OWNED_IF(return == LIST_OK) it);
// HEADER: void item_free(struct item *WEAVEC_OWNED it);
// LIST: enum status list_add(struct list *l, struct item *WEAVEC_OWNED_IF(return == LIST_OK) it) {
// MAIN: if (list_add(&l, it) != LIST_OK) {
// MAIN-NEXT: item_free(it);
// RAN: 11
// HOOKS: void *WEAVEC_OWNED (*grow)(void *WEAVEC_OWNED_IF(return), size_t);
// HOOKS: if (bigger == NULL) {
// HOOKS-NEXT: hooks.release(o->buffer);
// FORGOT: 0 after
// PUSH: int push(char *WEAVEC_OWNED text) {
// PUSH: free(text);
// PUSH-NEXT: return -1;
// ALONE: bool add(char *WEAVEC_OWNED_IF(return) text) {
// ALONE-NOT: free(text)
//--- push.h
int push(char *text);
void clear(void);
//--- push.c
#include "push.h"
#include <stdlib.h>
static char *items[4];
static int count;
int push(char *text) {
  if (count == 4) {
    return -1;
  }
  free(items[count]);
  items[count++] = text;
  return 0;
}
void clear(void) {
  while (count > 0) {
    free(items[--count]);
    items[count] = NULL;
  }
}
//--- use.c
#include "push.h"
#include <string.h>
int main(void) {
  for (int i = 0; i < 6; i++)
    push(strdup("text"));
  clear();
  return 0;
}
//--- alone.c
#include <stdbool.h>
#include <stdlib.h>
static char *last;
bool add(char *text) {
  if (last)
    return false;
  last = text;
  return true;
}
void drop(void) {
  free(last);
  last = NULL;
}
//--- list.h
struct item { char *name; struct item *next; };
struct list { struct item *head; int count; };
enum status { LIST_OK, LIST_FULL };
enum status list_add(struct list *l, struct item *it);
void list_clear(struct list *l);
struct item *item_new(const char *name);
void item_free(struct item *it);
//--- list.c
#include "list.h"
#include <stdlib.h>
#include <string.h>
enum status list_add(struct list *l, struct item *it) {
  if (l->count > 10)
    return LIST_FULL;
  it->next = l->head;
  l->head = it;
  l->count++;
  return LIST_OK;
}
void item_free(struct item *it) {
  if (!it) return;
  free(it->name);
  free(it);
}
void list_clear(struct list *l) {
  while (l->head) {
    struct item *it = l->head;
    l->head = it->next;
    item_free(it);
  }
  l->count = 0;
}
struct item *item_new(const char *name) {
  struct item *it = calloc(1, sizeof *it);
  if (!it) return NULL;
  it->name = strdup(name);
  return it;
}
//--- main.c
#include "list.h"
#include <stdio.h>
int main(void) {
  struct list l = {0};
  for (int i = 0; i < 20; i++) {
    struct item *it = item_new("x");
    if (!it) break;
    if (list_add(&l, it) != LIST_OK) {
      item_free(it);
      break;
    }
  }
  printf("%d\n", l.count);
  list_clear(&l);
  return 0;
}
//--- hooks.c
#include <stdlib.h>
struct hooks { void *(*allocate)(size_t); void (*release)(void *); void *(*grow)(void *, size_t); };
static struct hooks hooks = { malloc, free, realloc };
struct out { char *buffer; size_t length; };
static int ensure(struct out *o, size_t need) {
  char *bigger = NULL;
  if (need <= o->length) return 1;
  bigger = (char *)hooks.grow(o->buffer, need);
  if (bigger == NULL) {
    hooks.release(o->buffer);
    o->length = 0;
    o->buffer = NULL;
    return 0;
  }
  o->buffer = bigger;
  o->length = need;
  return 1;
}
int main(void) {
  struct out o = { NULL, 0 };
  if (!ensure(&o, 10) || !ensure(&o, 100)) return 1;
  o.buffer[99] = 0;
  hooks.release(o.buffer);
  return 0;
}
