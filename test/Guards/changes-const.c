// RFC 0062 §2: a change below a parameter that points to const, through what a
// finder that drops the const returned: no caller expects it.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// CHECK: user 0 admin 0
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
WEAVEC_SAFE_FILE;
struct user { int id; int admin; struct user *WEAVEC_OWNED next; };
struct list { struct user *WEAVEC_OWNED head; };
__attribute__((noinline)) static struct user *WEAVEC_OWNED make(int id, int admin) {
  struct user *u = calloc(1, sizeof *u);
  if (!u) abort();
  u->id = id; u->admin = admin;
  return u;
}
static struct user *find(const struct list *l) { return (struct user *)l->head; }
static void cut(struct user *u) {
  struct user *n = u->next;
  if (!n) return;
  u->next = n->next; n->next = NULL; free(n);
}
__attribute__((noinline)) static void touch(const struct list *l) {
  struct user *u = find(l);
  if (u) cut(u);
}
int main(void) {
  struct list l = {.head = make(1, 0)};
  l.head->next = make(2, 0);
  const struct user *second = l.head->next;
  touch(&l);
  struct user *WEAVEC_OWNED other = make(9, 1);
  printf("user %d admin %d\n", second->id, second->admin);
  free(other);
  free(l.head->next); l.head->next = NULL;
  free(l.head); l.head = NULL;
  return 0;
}
