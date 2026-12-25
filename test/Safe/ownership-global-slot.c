// RFC 0043 amendment 38: a block is taken out of a global (or an element of
// an array), which is cleared once the loop or the branch that frees it is
// over. In between nothing runs that could read it.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// RUN: %weavec_cc -O2 -fweavec-safe -DRUN %s -o %t && %t
// expected-note@* 0+ {{}}
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
};
struct vm {
  struct node *WEAVEC_OWNED objects;
  int n;
};
static struct vm vm;
static struct node *WEAVEC_OWNED head;
static char *WEAVEC_OWNED title;

int push(const char *s) {
  struct node *n = malloc(sizeof *n);
  if (!n)
    return 0;
  n->name = strdup(s);
  n->next = head;
  head = n;
  return 1;
}

void clear_while(void) {
  struct node *n = head;
  while (n) {
    struct node *next = n->next;
    free(n->name);
    free(n);
    n = next;
  }
  head = NULL;
}

void clear_for(void) {
  for (struct node *n = vm.objects, *next; n; n = next) {
    next = n->next;
    free(n->name);
    free(n);
  }
  vm.objects = NULL;
}

void clear_assigned(void) {
  struct node *n, *next;
  for (n = vm.objects; n; n = next) {
    next = n->next;
    free(n->name);
    free(n);
  }
  vm.objects = NULL;
}

void clear_steps(void) {
  while (head) {
    struct node *n = head;
    head = n->next;
    free(n->name);
    free(n);
  }
}

void clear_static(void) {
  static struct vm m;
  for (struct node *o = m.objects; o;) {
    struct node *next = o->next;
    free(o->name);
    free(o);
    o = next;
  }
  m.objects = NULL;
}

void clear_tested(void) {
  char *t;
  if ((t = title) != NULL)
    free(t);
  title = NULL;
}

#ifndef RUN
static int look(void) { return vm.objects ? vm.n : 0; }
static int take(struct node *WEAVEC_OWNED n) {
  if (n)
    free(n->name);
  if (n && n->next)
    abort();
  free(n);
  return 1;
}

void in_branch(void) {
  if (take(vm.objects)) // expected-error {{'vm.objects' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    vm.n = look();
  vm.objects = NULL;
}
void in_loop(void) {
  struct node *n, *next;
  for (n = vm.objects; n; n = next) { // expected-error {{'vm.objects' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    next = n->next;
    free(n->name);
    free(n);
    vm.n = look();
  }
  vm.objects = NULL;
}
void after_loop(void) {
  struct node *n = vm.objects; // expected-error {{'vm.objects' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  while (n) {
    struct node *next = n->next;
    free(n->name);
    free(n);
    n = next;
  }
  vm.n = look();
  vm.objects = NULL;
}
void in_while(void) {
  while (take(vm.objects)) { // expected-error {{'vm.objects' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    vm.n = look();
    break;
  }
  vm.objects = NULL;
}
void returns(void) {
  if (take(vm.objects)) // expected-error {{'vm.objects' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    return;
  vm.objects = NULL;
}
void in_operand(void) {
  int n = take(vm.objects) + look(); // expected-error {{'vm.objects' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  vm.objects = NULL;
  vm.n = n;
}
void loop_returns(int k) {
  struct node *n = vm.objects; // expected-error {{'vm.objects' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  while (n) {
    struct node *next = n->next;
    free(n->name);
    free(n);
    n = next;
    if (k)
      return; // expected-error 0+ {{weavec-safe:}}
  }
  vm.objects = NULL;
}
#endif

int main(void) {
  title = strdup("t");
  for (int i = 0; i < 2; i++) {
    if (!push("a") || !push("b"))
      return 1;
    if (i)
      clear_while();
    else
      clear_steps();
    if (head)
      return 2;
    if (!push("c") || !push("d"))
      return 1;
    vm.objects = head;
    head = NULL;
    if (i)
      clear_for();
    else
      clear_assigned();
    if (vm.objects)
      return 3;
  }
  clear_static();
  clear_tested();
  return title != NULL;
}
