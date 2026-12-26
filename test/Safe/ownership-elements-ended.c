// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0043, amendment 164: elements whose blocks are released one by one before
// their array ends, and an element that turned out to be null.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct item {
  char *WEAVEC_OWNED name;
  char *WEAVEC_OWNED text;
};

void item_clear(struct item *item) {
  free(item->name);
  item->name = NULL;
  free(item->text);
  item->text = NULL;
}

// The array is released after its elements' blocks.
int in_turn(void) {
  struct item *t = calloc(2, sizeof *t);
  if (!t)
    return 1;
  t[0].name = strdup("a");
  if (!t[0].name) {
    free(t); // The one element that was filled is null.
    return 1;
  }
  t[0].text = strdup("b");
  t[1].name = strdup("c");
  free(t[1].name);
  free(t[0].text);
  free(t[0].name);
  free(t);
  return 0;
}

int one_of(size_t i) {
  struct item *t = calloc(4, sizeof *t);
  if (!t)
    return 1;
  if (i > 3 || (t[i].name = strdup("a")) == NULL) {
    free(t);
    return 1;
  }
  free(t[i].name);
  free(t);
  return 0;
}

// A local array ends with its function.
char *WEAVEC_OWNED two_names(int which) {
  char *names[2] = {0};
  names[0] = strdup("a");
  names[1] = strdup("b");
  if (!names[0] || !names[1]) {
    free(names[0]);
    free(names[1]);
    return NULL;
  }
  if (which == 0) {
    free(names[1]);
    return names[0];
  }
  puts(names[1]);
  free(names[0]);
  char *result = names[1];
  return result;
}

// What is still read, or may be.
int twice(void) {
  struct item *t = calloc(2, sizeof *t);
  if (!t)
    return 1;
  t[0].name = strdup("a");
  free(t[0].name); // expected-error {{'t[0].name' is moved out and still holds the pointer}}
  free(t[0].name);
  free(t);
  return 0;
}

int perhaps_the_same(size_t i, size_t j) {
  char *names[2] = {0};
  if (i > 1 || j > 1)
    return 1;
  names[i] = strdup("a");
  free(names[i]); // expected-error {{'names[i]' is moved out and still holds the pointer}}
  free(names[j]);
  return 0;
}

int in_a_loop(int n) {
  char *names[2] = {0};
  names[0] = strdup("a");
  for (int k = 0; k < n; k++) {
    free(names[0]); // expected-error {{'names[0]' is moved out and still holds the pointer}}
  }
  return 0;
}

int out_of_a_loop(int n) {
  char *names[2] = {0};
  names[0] = strdup("a");
  for (int k = 0; k < n; k++) {
    free(names[0]); // expected-error {{'names[0]' is moved out and still holds the pointer}}
    if (k == 3)
      break;
    return 1;
  }
  free(names[0]);
  return 0;
}

int read_after(void) {
  char *names[2] = {0};
  names[0] = strdup("a");
  free(names[0]); // expected-error {{'names[0]' is moved out and still holds the pointer}}
  puts(names[0]);
  return 0;
}

// Another element may hold its block, and a changed index names another.
int another_holds(void) {
  struct item *t = calloc(2, sizeof *t);
  if (!t)
    return 1;
  t[1].name = strdup("a");
  t[0].name = strdup("b");
  if (!t[0].name) {
    free(t); // expected-error {{the elements of 't' may still own blocks when 't' is released: 't[i].name'}}
    return 1;
  }
  item_clear(&t[0]);
  item_clear(&t[1]);
  free(t);
  return 0;
}

int another_index(size_t i) {
  struct item *t = calloc(4, sizeof *t);
  if (!t)
    return 1;
  if (i > 2) {
    free(t);
    return 1;
  }
  t[i++].name = strdup("a");
  if (!t[i].name) {
    free(t); // expected-error {{the elements of 't' may still own blocks when 't' is released: 't[i].name'}}
    return 1;
  }
  item_clear(&t[i]);
  free(t);
  return 0;
}
