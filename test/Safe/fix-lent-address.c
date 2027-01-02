// RFC 0061, amendment 57: a function that only borrows a list is not proposed
// to take it over where it gives the address of its parameter to a function
// that finds a place in the list.
//
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -w -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct var {
  char *WEAVEC_OWNED name;
  double value;
  struct var *WEAVEC_OWNED next;
};
void vars_free(struct var *WEAVEC_OWNED v);
static struct var *WEAVEC_OWNED *find(struct var *WEAVEC_OWNED *head,
                                      const char *name) {
  while (*head && strcmp((*head)->name, name) != 0)
    head = &(*head)->next;
  return head;
}
double read(struct var *vars, const char *name) {
  // CHECK: [[@LINE+3]]:26: error: parameter 1 of 'find' points to owners
  // CHECK: note: choice: 'read' only borrows 'vars' from its callers: give it the address of their pointer ('struct var **vars') and pass that on, or read the block with a function that takes no address of a pointer
  // CHECK-NOT: declare it 'struct var *WEAVEC_OWNED vars'
  struct var **at = find(&vars, name);
  return *at ? (*at)->value : 0;
}
// (One that gives the list back has it.)
struct var *drop(struct var *vars, const char *name) {
  // CHECK: [[@LINE+2]]:26: error: parameter 1 of 'find' points to owners
  // CHECK: note: fix (likely): declare it 'struct var *WEAVEC_OWNED vars'
  struct var **at = find(&vars, name);
  if (*at)
    (*at)->value = 0;
  return vars;
}
