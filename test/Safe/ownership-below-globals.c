// RFC 0043 amendment 190: an element of a table that a global points to, or a
// member of what it points to, is one place while nothing may change what leads
// to it: a node that was read from it, and for which null was stored, owns its
// block. (bc keeps a stack for each variable so.)
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -DRUN %s -o %t && %t | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct var {
  int value;
  struct var *WEAVEC_OWNED next;
};
struct machine {
  struct var *WEAVEC_OWNED stack;
  struct var *WEAVEC_OWNED spare[4];
};

struct var *WEAVEC_OWNED *WEAVEC_OWNED variables;
struct machine *WEAVEC_OWNED machine;
void other(void);

static void pushVariable(int i, int value) {
  struct var *v = malloc(sizeof *v);
  if (v == NULL)
    abort();
  v->value = value;
  v->next = variables[i];
  variables[i] = v;
}

static int popVariable(int i) {
  int value = -1;
  struct var *v = variables[i];
  variables[i] = NULL;
  if (v != NULL) {
    value = v->value;
    variables[i] = v->next;
    free(v);
  }
  return value;
}

static int popStack(void) {
  int value = -1;
  struct var *v = machine->stack;
  machine->stack = NULL;
  if (v != NULL) {
    value = v->value;
    machine->stack = v->next;
    free(v);
  }
  return value;
}

static void toSpare(int i) {
  struct var *v = variables[i];
  if (v != NULL) {
    variables[i] = v->next;
    v->next = machine->spare[i];
    machine->spare[i] = v;
  }
}

static int popSpare(int i) {
  int value = -1;
  struct var *v = machine->spare[i];
  machine->spare[i] = NULL;
  if (v != NULL) {
    value = v->value;
    machine->spare[i] = v->next;
    free(v);
  }
  return value;
}

int main(void) {
  variables = calloc(4, sizeof *variables);
  machine = calloc(1, sizeof *machine);
  if (variables == NULL || machine == NULL)
    abort();
  // CHECK: -1 -1 -1
  printf("%d %d %d\n", popVariable(1), popStack(), popSpare(1));
  for (int i = 1; i < 6; ++i)
    pushVariable(1, i);
  toSpare(1);
  toSpare(1);
  machine->stack = variables[1];
  variables[1] = NULL;
  pushVariable(1, 6);
  // CHECK: 4 5 -1
  int first = popSpare(1), second = popSpare(1);
  printf("%d %d %d\n", first, second, popSpare(1));
  // CHECK: 6 -1
  first = popVariable(1);
  printf("%d %d\n", first, popVariable(1));
  // CHECK: 3 2 1 -1
  for (int i = 0; i < 4; ++i)
    printf("%d ", popStack());
  printf("\n");
  free(variables);
  variables = NULL;
  free(machine);
  machine = NULL;
}

#ifndef RUN
void lost(int i) {
  struct var *v = variables[i];
  variables[i] = NULL;
  free(v); // expected-error {{'v->next' may still own its block when 'v' is released [weavec-safe:owner-leak]}}
}

// Another element.
void moved(int i) {
  struct var *v = variables[i]; // expected-error {{'variables[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  ++i;
  variables[i] = NULL;
  if (v != NULL) {
    v->next = NULL;
    free(v);
  }
}

// Another machine, perhaps.
void called(void) {
  struct var *v = machine->stack;
  other();
  machine->stack = NULL;
  if (v != NULL) {
    v->next = NULL;
    free(v); // expected-error {{'v' is given up while 'machine->stack' still owns its block [weavec-safe:owner-moved]}}
  }
}
#endif
