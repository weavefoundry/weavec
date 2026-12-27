// RFC 0043 amendment 185: a stack of nodes that locals hold: `node = top; top =
// top->next; free(node);`, also where `node` made the nodes before; one in a
// table of a global, and a push to a global that sets the node's members after
// its link.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct stk {
  long digit;
  struct stk *WEAVEC_OWNED next;
};
struct stk *WEAVEC_OWNED make(void);

void pop_each(void) {
  struct stk *digits = make(), *temp;
  while (digits != NULL) {
    temp = digits;
    digits = digits->next;
    free(temp);
  }
}

void pop_inside(void) {
  struct stk *digits = make();
  while (digits != NULL) {
    struct stk *temp = digits;
    digits = digits->next;
    free(temp);
  }
}

void pop_given(struct stk *WEAVEC_OWNED digits) {
  while (digits != NULL) {
    struct stk *temp = digits;
    digits = digits->next;
    free(temp);
  }
}

void pop_in_condition(void) {
  struct stk *digits = NULL;
  digits = make();
  struct stk *temp;
  while ((temp = digits) != NULL) {
    digits = digits->next;
    free(temp);
  }
}

void pop_through_copy(void) {
  struct stk *digits = NULL;
  digits = make();
  struct stk *temp;
  while (digits != NULL) {
    temp = digits;
    digits = temp->next;
    free(temp);
  }
}

void push_then_pop(unsigned long v) {
  struct stk *digits = NULL, *temp;
  while (v != 0) {
    temp = malloc(sizeof *temp);
    if (temp == NULL)
      abort();
    temp->digit = (long)(v % 10);
    temp->next = digits;
    digits = temp;
    v /= 10;
  }
  while (digits != NULL) {
    temp = digits;
    digits = digits->next;
    free(temp);
  }
}

static struct stk *WEAVEC_OWNED list;
static struct stk *WEAVEC_OWNED table[8];
static int ix;

int push(int v) {
  struct stk *n = malloc(sizeof *n);
  if (n == NULL)
    return 0;
  n->next = list;
  n->digit = v;
  list = n;
  return 1;
}

void pop_slot(void) {
  struct stk *t = table[ix];
  if (t != NULL) {
    table[ix] = t->next;
    free(t);
  }
}

static struct stk *WEAVEC_OWNED grown(struct stk *WEAVEC_OWNED s, long digit) {
  struct stk *n = malloc(sizeof *n);
  if (n == NULL)
    abort();
  n->digit = digit;
  n->next = s;
  return n;
}
void push_slot(char f) { table[(int)f] = grown(table[(int)f], 1); }

// What could read the place in between, or make it another, stops it.
static void look(void) {
  if (list != NULL)
    list->digit++;
}
static void change(void) { ix = 3; }

int push_and_look(void) {
  struct stk *n = malloc(sizeof *n);
  if (n == NULL)
    return 0;
  n->next = list; // expected-error {{'list' is moved out and still holds the pointer}}
  look();
  list = n;
  return 1;
}

int push_and_read(void) {
  struct stk *n = malloc(sizeof *n);
  if (n == NULL)
    return 0;
  n->next = list; // expected-error {{'list' is moved out and still holds the pointer}}
  n->digit = list->digit;
  list = n;
  return 1;
}

int push_and_read_through(struct stk *WEAVEC_OWNED *at) {
  struct stk *n = malloc(sizeof *n);
  if (n == NULL)
    return 0;
  n->next = list; // expected-error {{'list' is moved out and still holds the pointer}}
  n->digit = (*at)->digit;
  list = n;
  return 1;
}

void pop_another(void) {
  struct stk *t = table[ix]; // expected-error {{'table[ix]' is moved out and still holds the pointer}}
  if (t != NULL) {
    ix = 2;
    table[ix] = t->next;
    free(t);
  }
}

void pop_after_call(void) {
  struct stk *t = table[ix]; // expected-error {{'table[ix]' is moved out and still holds the pointer}}
  if (t != NULL) {
    change();
    table[ix] = t->next;
    free(t);
  }
}

void pop_after_store(int *p) {
  struct stk *t = table[ix]; // expected-error {{'table[ix]' is moved out and still holds the pointer}}
  if (t != NULL) {
    *p = 2;
    table[ix] = t->next;
    free(t);
  }
}
