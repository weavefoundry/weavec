// Counted strings, and a table that finds them and owns none (RFC 0064).
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct atom {
  struct atom *next;
  unsigned hash;
  int users;
  char name[];
} atom;
static atom *table[31];
static unsigned hash_of(const char *s) {
  unsigned h = 5381;
  while (*s)
    h = h * 33 + (unsigned char)*s++;
  return h;
}
static atom *atom_get(const char *s) {
  unsigned h = hash_of(s);
  for (atom *a = table[h % 31]; a; a = a->next)
    if (a->hash == h && strcmp(a->name, s) == 0) {
      a->users++;
      return a;
    }
  atom *a = malloc(sizeof(atom) + strlen(s) + 1);
  if (!a)
    abort();
  strcpy(a->name, s);
  a->hash = h;
  a->users = 1;
  a->next = table[h % 31];
  table[h % 31] = a;
  return a;
}
static void atom_put(atom *a) {
  if (--a->users > 0)
    return;
  atom **p = &table[a->hash % 31];
  while (*p != a)
    p = &(*p)->next;
  *p = a->next;
  free(a);
}
int main(void) {
  atom *x = atom_get("x"), *y = atom_get("y"), *x2 = atom_get("x");
  printf("%d %d %d\n", x == x2, x->users, y->users);
  atom_put(x);
  printf("%s %d\n", x2->name, x2->users);
  atom_put(x2);
  atom_put(y);
  int n = 0;
  for (int i = 0; i < 31; i++)
    if (table[i])
      n++;
  printf("%d left\n", n);
  return 0;
}
