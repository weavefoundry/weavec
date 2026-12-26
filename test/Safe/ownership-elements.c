// RFC 0043 amendment 29: a `memmove` of whole elements within one array of
// owners moves them, and what it leaves of its source is cleared; a slot that
// gave its block up is written over by its whole element, with a value that
// does not read it.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -isystem %S/Inputs/fortified -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -O0 -fweavec-safe -DRUN %s -o %t.0 && %t.0 | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -DRUN %s -o %t.2 && %t.2 | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full -D_FORTIFY_SOURCE=3 -DRUN %s -o %t.f && %t.f | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct entry { char *WEAVEC_OWNED name; int value; };
struct table { struct entry *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at; size_t n, cap; };
struct names { char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at; size_t n, cap; };

static void table_remove(struct table *t, size_t i) {
  free(t->at[i].name);
  memmove(&t->at[i], &t->at[i + 1], (t->n - i - 1) * sizeof t->at[i]);
  t->n--;
}
static void table_insert(struct table *t, size_t i, struct entry e) {
  if (t->n == t->cap)
    abort();
  memmove(t->at + i + 1, t->at + i, (t->n - i) * sizeof *t->at);
  t->at[i] = e;
  t->n++;
}
static void names_shift(struct names *v) {
  free(v->at[0]);
  memmove(v->at, v->at + 1, --v->n * sizeof(v->at[0]));
}
static void names_swap_remove(struct names *v, size_t i) {
  free(v->at[i]);
  v->n--;
  v->at[i] = v->at[v->n];
  v->at[v->n] = NULL;
}
static void table_swap_remove(struct table *t, size_t i) {
  free(t->at[i].name);
  t->n--;
  t->at[i] = t->at[t->n];
  t->at[t->n] = (struct entry){0};
}
int main(void) {
  struct table t = {.at = calloc(8, sizeof(struct entry)), .n = 0, .cap = 8};
  if (!t.at)
    return 1;
  const char *words[] = {"one", "two", "three", "four", "five"};
  for (int i = 0; i < 5; i++)
    table_insert(&t, (size_t)i / 2, (struct entry){strdup(words[i]), i});
  // CHECK: two four five three one
  for (size_t i = 0; i < t.n; i++)
    printf("%s%c", t.at[i].name, i + 1 < t.n ? ' ' : '\n');
  table_remove(&t, 1);
  table_remove(&t, 3);
  table_swap_remove(&t, 0);
  // CHECK-NEXT: three five
  for (size_t i = 0; i < t.n; i++)
    printf("%s%c", t.at[i].name, i + 1 < t.n ? ' ' : '\n');
  // What a move leaves is cleared.
  // CHECK-NEXT: left 0
  int left = 0;
  for (size_t i = t.n; i < t.cap; i++)
    left += t.at[i].name != NULL;
  printf("left %d\n", left);
  for (size_t i = 0; i < t.cap; i++)
    free(t.at[i].name);
  free(t.at);

  struct names v = {.at = calloc(4, sizeof(char *)), .n = 4, .cap = 4};
  if (!v.at)
    return 1;
  for (int i = 0; i < 4; i++)
    v.at[i] = strdup(words[i]);
  names_shift(&v);
  names_swap_remove(&v, 0);
  // CHECK-NEXT: four three (null) (null)
  for (size_t i = 0; i < v.cap; i++) {
    const char *name = v.at[i];
    printf("%s%c", name ? name : "(null)", i < 3 ? ' ' : '\n');
  }
  for (size_t i = 0; i < v.cap; i++)
    free(v.at[i]);
  free(v.at);
  return 0;
}

// The array is a member, of owners or of pointers that own nothing.
struct shell {
  char *WEAVEC_OWNED history[4];
  const char *names[4];
  int n;
};
void remember(struct shell *s, const char *line, const char *name) {
  char *made = strdup(line);
  if (!made)
    return;
  if (s->n == 4) {
    free(s->history[0]);
    memmove(&s->history[0], &s->history[1], 3 * sizeof s->history[0]);
    memmove(s->names, s->names + 1, 3 * sizeof(s->names[0]));
    s->n--;
  }
  s->names[s->n] = "x";
  s->history[s->n++] = made;
}

#ifndef RUN
char *WEAVEC_OWNED make(struct table *t);
char *WEAVEC_OWNED copy(const char *s);
// Another array, a part of an element, a slot the move leaves as it was.
void between(struct table *t, struct table *u) {
  memmove(t->at, u->at, u->n * sizeof *u->at); // expected-error {{copying 'struct entry' as bytes would leave two owners of its blocks [weavec-safe:owner-source]}}
}
void copied(struct table *t) {
  memcpy(&t->at[0], &t->at[1], sizeof *t->at); // expected-error {{copying 'struct entry' as bytes would leave two owners of its blocks [weavec-safe:owner-source]}}
}
void swapped(struct shell *s) {
  // expected-error@+1 2 {{the address of a pointer field cannot leave a safe function [weavec-safe:field-address]}}
  memmove(&s->history[0], &s->names[1], sizeof s->names[0]); // expected-error {{}}
}
void part(struct table *t, size_t bytes) {
  // expected-error@+1 {{writing 'struct entry' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
  memmove(&t->at[0], &t->at[1], bytes); // expected-error {{copying 'struct entry' as bytes would leave two owners of its blocks [weavec-safe:owner-source]}}
}
void stale(struct table *t, size_t i) {
  free(t->at[i].name); // expected-error {{'t->at[i].name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  memmove(&t->at[i + 1], &t->at[i + 2], (t->n - i - 2) * sizeof t->at[i]);
  t->n--;
}
void read(struct table *t, size_t i) {
  free(t->at[i].name); // expected-error {{'t->at[i].name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  puts(t->at[i].name);
  memmove(&t->at[i], &t->at[i + 1], (t->n - i - 1) * sizeof t->at[i]);
  t->n--;
}
void cursor(struct table *t, size_t i) {
  struct entry *e = &t->at[i];
  free(e->name);
  memmove(e, e + 1, (t->n - i - 1) * sizeof *e);
  t->n--;
}
// The value read the block that was released.
void reads(struct table *t, size_t i) {
  free(t->at[i].name); // expected-error {{'t->at[i].name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  t->at[i].name = strdup(t->at[i].name);
}
void passes(struct table *t, size_t i) {
  free(t->at[i].name); // expected-error {{'t->at[i].name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  t->at[i].name = make(t);
}
void apart(struct table *t, size_t i, const char *text) {
  free(t->at[i].name);
  t->at[i].name = copy(text);
}
#endif
