// RFC 0043 amendment 189: a table of owners grows: the loop copies each into
// the larger one, and what stands between the loop and the release of the old
// one only sets variables and members.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

extern char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) names;
extern int count;
extern int longest;

void more_names(void) {
  int old_count = count;
  char *WEAVEC_OWNED *old_names = names;
  char *WEAVEC_OWNED *fresh = calloc((size_t)old_count + 32, sizeof(char *));
  if (fresh == NULL)
    abort();
  for (int i = 0; i < old_count; i++)
    fresh[i] = old_names[i];
  names = fresh;
  count = old_count + 32;
  free(old_names);
}

void read_between(void) {
  int old_count = count;
  char *WEAVEC_OWNED *old_names = names;
  char *WEAVEC_OWNED *fresh = calloc((size_t)old_count + 32, sizeof(char *));
  if (fresh == NULL)
    abort();
  for (int i = 0; i < old_count; i++)
    fresh[i] = old_names[i]; // expected-error {{'old_names[i]' is moved out and still holds the pointer}}
  names = fresh;
  longest = old_names[0][0];
  count = old_count + 32;
  free(old_names);
}

struct map {
  int cap;
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) slots;
};

void another_between(struct map *m, struct map *other,
                     char *WEAVEC_OWNED *WEAVEC_COUNTED_BY(n) to, int n) {
  for (int i = 0; i < m->cap && i < n; i++)
    to[i] = m->slots[i]; // expected-error {{'m->slots[i]' is moved out and still holds the pointer}}
  m = other;
  free(m->slots); // expected-error {{the elements of 'other->slots' may still own blocks when 'other->slots' is released: 'other->slots[i]'}}
  m->slots = NULL;
  m->cap = 0;
}
