// RFC 0043 amendments 285 and 286: structs on the frame, and arrays of them,
// whose owners' members are given what lasts as long as they do; and the
// owners in arrays that are members of an element.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
enum type { T_INT, T_TEXT };
struct value {
  enum type type;
  union {
    long i WEAVEC_WHEN(T_INT);
    char *WEAVEC_OWNED s WEAVEC_WHEN(T_TEXT);
  } as WEAVEC_TAGGED_BY(type);
};
struct column {
  char *WEAVEC_OWNED name;
  int type;
};
struct columns {
  struct column first;
  struct column *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) all;
  int n;
};
bool value_eq(const struct value *a, const struct value *b);
int create(const char *name, const struct column *WEAVEC_COUNTED_BY(n) columns,
           int n);
void change(struct column *WEAVEC_COUNTED_BY(n) columns, int n);
const char *named(const struct column *c);
void keeps(const char *WEAVEC_ESCAPES s);
int key_b1(void) {
// expected-error@+2 {{'name' is an owner and a string literal is not a heap block [weavec-safe:owner-source]}}
// expected-error@+1 {{'name' is an owner and a string literal is not a heap block [weavec-safe:owner-source]}}
  struct column all[] = {{"id", 1}, {"name", 2}};
  change(all, 2);
  return 0;
}
int key_b2(void) {
// expected-error@+2 {{'name' is an owner and a string literal is not a heap block [weavec-safe:owner-source]}}
// expected-error@+1 {{'name' is an owner and a string literal is not a heap block [weavec-safe:owner-source]}}
  struct column all[] = {{"id", 1}, {"name", 2}};
  free(all[0].name);
  return 0;
}
void key_b3(struct columns *t) {
// expected-error@+2 {{'name' is an owner and a string literal is not a heap block [weavec-safe:owner-source]}}
// expected-error@+1 {{'name' is an owner and a string literal is not a heap block [weavec-safe:owner-source]}}
  struct column all[] = {{"id", 1}, {"name", 2}};
// expected-error@+1 {{'t->first.name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  t->first = all[0];
}
int key_b4(void) {
  struct column key = {0};
  {
    char buf[8] = "x";
// expected-error@+1 {{'key.name' is an owner and 'buf' is the address of an object, not a block to release [weavec-safe:owner-source]}}
    key.name = buf;
  }
  return create("x", &key, 1);
}
int key_b5(char *text) {
// expected-error@+1 {{'s' is an owner and 'text' is borrowed for this call [weavec-safe:owner-source]}}
  struct value cells[2] = {{T_INT, {.i = 3}}, {T_TEXT, {.s = text}}};
  free(cells[1].as.s);
  return 0;
}
const char *key_b6(void) {
  char buf[8] = "x";
// expected-error@+1 {{'name' is an owner and 'buf' is the address of an object, not a block to release [weavec-safe:owner-source]}}
  struct column key = {buf, 1};
  return key.name;
}
const char *key_b7(void) {
  char buf[8] = "x";
  struct column key[] = {{buf, 1}};
  return named(&key[0]);
}
void key_b8(void) {
// expected-error@+1 {{'name' is an owner and a string literal is not a heap block [weavec-safe:owner-source]}}
  struct column key[] = {{strdup("a"), 1}, {"b", 1}};
  create("x", key, 2);
}
void key_b9(char *t) {
// expected-error@+2 {{'name' is an owner and 't' is borrowed for this call [weavec-safe:owner-source]}}
// expected-error@+1 {{'name' is an owner and a string literal is not a heap block [weavec-safe:owner-source]}}
  struct column key[] = {{t, 1}, {"b", 1}};
  keeps(key[0].name);
}
struct column key_b10(char *t) {
// expected-error@+2 {{'name' is an owner and 't' is borrowed for this call [weavec-safe:owner-source]}}
// expected-error@+1 {{'name' is an owner and a string literal is not a heap block [weavec-safe:owner-source]}}
  struct column key[] = {{t, 1}, {"b", 1}};
  return key[0];
}
int key_b11(void) {
  struct column all[2];
  all[0].name = strdup("x");
// expected-error@+1 {{'all[1].name' is an owner and a string literal is not a heap block [weavec-safe:owner-source]}}
  all[1].name = "x";
  return create("x", all, 2);
}
int key_b12(struct columns *t) {
  struct column key = {t->all[0].name, 1};
  free(t->all);
// expected-error@+2 {{returning while 'key.name' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{'t->all' is left moved when 'key_b12' returns [weavec-safe:owner-moved]}}
  return create("x", &key, 1);
}
int key_g1(void) {
  const char *id = "id";
  struct column all[] = {{(char *)id, 1}, {"name", 2}};
  return create("x", all, (int)(sizeof all / sizeof all[0]));
}
int key_g2(int k) {
  int r = 0;
  for (int i = 0; i < k; i++) {
    char name[16];
    snprintf(name, sizeof name, "%d", i);
    struct value cells[3] = {
        {T_INT, {.i = i}}, {T_TEXT, {.s = name}}, {T_INT, {.i = 1}}};
    if (i == 2)
      cells[2].type = T_INT;
    r += value_eq(cells, &cells[1]);
  }
  return r;
}
void key_g3(void) {
  struct column all[] = {{"id", 1}, {"name", 2}};
  for (size_t i = 0; i < 2; i++)
    printf("%s %d %zu\n", all[i].name, all[i].type, strlen(all[i].name));
}
int key_g4(char *t) {
  struct column all[3] = {{0}};
  all[0].name = t;
  all[1].name = "b";
  all[2].type = 3;
  return create("x", all, 3);
}
static bool same(const struct column *a, const struct column *b) {
  return a->type == b->type && strcmp(a->name, b->name) == 0;
}
int key_g5(char *t) {
  struct column all[2] = {{t, 1}, {t, 2}};
  return same(&all[0], &all[1]) || same(all, all + 1);
}
// Amendment 286: arrays inside the elements of a table.
struct cell {
  char *WEAVEC_OWNED s;
  int n;
};
struct row {
  struct cell cells[3];
  char *WEAVEC_OWNED name;
  char *WEAVEC_OWNED words[2];
};
struct table {
  struct row *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) rows;
  size_t count;
};
void use(struct table *t);
void g1(struct table *t) {
  for (size_t i = 0; i < t->count; i++)
    for (int k = 0; k < 3; k++)
      free(t->rows[i].cells[k].s);
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
void g2(struct table *t) {
  for (size_t i = 0; i < t->count; i++) {
    free(t->rows[i].name);
    for (int k = 0; k < 3; k++) {
      free(t->rows[i].cells[k].s);
    }
    for (int k = 0; k < 2; k++)
      free(t->rows[i].words[k]);
  }
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
void g3(struct table *t) {
  for (size_t i = 0; i < t->count; i++) {
    free(t->rows[i].cells[0].s);
    free(t->rows[i].cells[1].s);
    free(t->rows[i].cells[2].s);
    free(t->rows[i].name);
  }
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
void g4(struct table *t) {
  for (size_t i = 0; i < t->count; i++)
    for (int k = 0; k < 3; k++)
      if (t->rows[i].cells[k].n)
        free(t->rows[i].cells[k].s);
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
void b1(struct table *t) {
  for (size_t i = 0; i < t->count; i++)
    for (int k = 0; k < 3; k++)
// expected-error@+1 {{'t->rows[i].cells[k].s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
      free(t->rows[i].cells[k].s);
}
void b2(struct table *t) {
  for (size_t i = 0; i < t->count; i++)
    for (int k = 0; k < 3; k++)
// expected-error@+1 {{'t->rows[i].cells[1].s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
      free(t->rows[i].cells[1].s);
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
void b3(struct table *t) {
  for (size_t i = 0; i < t->count; i++)
    for (int k = 0; k < 3; k++)
// expected-error@+1 {{'t->rows[0].cells[k].s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
      free(t->rows[0].cells[k].s);
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
void b4(struct table *t) {
  for (size_t i = 0; i < t->count; i++)
    for (int k = 0; k < 3; k++)
// expected-error@+1 {{'t->rows[i].cells[k].s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
      free(t->rows[i].cells[k].s);
  use(t);
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
void b5(struct table *t) {
  for (size_t i = 0; i < t->count; i++) {
    for (int k = 0; k < 3; k++)
// expected-error@+1 {{'t->rows[i].cells[k].s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
      free(t->rows[i].cells[k].s);
    if (t->rows[i].cells[0].s[0])
      t->count--;
  }
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
void b6(struct table *t) {
  for (size_t i = 0; i < t->count;)
    for (int k = 0; k < 3; k++, i++)
// expected-error@+1 {{'t->rows[i].cells[k].s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
      free(t->rows[i].cells[k].s);
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
void b7(struct table *t) {
  for (size_t i = 0; i < t->count; i++) {
// expected-error@+1 {{'t->rows[i].cells[0].s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(t->rows[i].cells[0].s);
    free(t->rows[i].cells[0].s);
  }
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
void b8(struct table *t) {
  for (size_t i = 0; i < t->count; i++) {
// expected-error@+1 {{'t->rows[i].cells[1].s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(t->rows[i].cells[1].s);
    for (int k = 0; k < 3; k++)
      free(t->rows[i].cells[k].s);
  }
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
void b9(struct table *t) {
  for (int r = 0; r < 2; r++)
    for (size_t i = 0; i < t->count; i++)
      for (int k = 0; k < 3; k++)
// expected-error@+1 {{'t->rows[i].cells[k].s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
        free(t->rows[i].cells[k].s);
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
void b10(struct table *t) {
  for (size_t i = 0; i < t->count; i++) {
    for (int k = 0; k < 3; k++)
// expected-error@+1 {{'t->rows[i].cells[k].s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
      free(t->rows[i].cells[k].s);
    for (int k = 0; k < 3; k++)
      free(t->rows[i].cells[k].s);
  }
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
void b11(struct table *t) {
  for (size_t i = 0; i < t->count; i++) {
    for (int k = 0; k < 3; k++)
// expected-error@+1 {{'t->rows[i].cells[k].s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
      free(t->rows[i].cells[k].s);
    free(t->rows[i].cells[2].s);
  }
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
void b12(struct table *t) {
  for (size_t i = 0; i < t->count; i++) {
// expected-error@+1 {{'t->rows[i].cells[1].s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(t->rows[i].cells[1].s);
    t->rows[i].cells[2].n = t->rows[i].cells[t->rows[i].cells[0].n].s != NULL;
  }
  free(t->rows);
  t->rows = NULL;
  t->count = 0;
}
