// RFC 0043 amendment 40: a loop that shifts the elements of an array by one
// assigns in each turn the element it moved from in the turn before. Only the
// last one is left there twice, and the statement after the loop assigns it.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct entry {
  char *WEAVEC_OWNED key;
  int count;
};
struct set {
  char *WEAVEC_OWNED *WEAVEC_OWNED keys;
  struct entry *WEAVEC_OWNED items;
  int *WEAVEC_OWNED ranks;
  size_t n, cap;
};

// Opening a gap, by an index, by the loop's own, and one further on.
void insert_at(struct set *s, size_t i, char *WEAVEC_OWNED k) {
  for (size_t j = s->n; j > i; j--)
    s->keys[j] = s->keys[j - 1];
  s->keys[i] = k;
  s->n++;
}
void insert_sorted(struct set *s, char *WEAVEC_OWNED k) {
  size_t j = s->n++;
  while (j > 0 && strcmp(s->keys[j - 1], k) > 0) {
    s->keys[j] = s->keys[j - 1];
    j--;
  }
  s->keys[j] = k;
}
void insert_breaking(struct set *s, char *WEAVEC_OWNED k) {
  size_t j;
  for (j = s->n; j > 0; --j) {
    if (strcmp(s->keys[j - 1], k) <= 0)
      break;
    s->keys[j] = s->keys[j - 1];
  }
  s->keys[j] = k;
}
void insert_after(struct set *s, int i, char *WEAVEC_OWNED k) {
  for (int j = (int)s->n - 1; j > i; j--)
    s->keys[j + 1] = s->keys[j];
  s->n++;
  s->keys[i + 1] = k;
}
void insert_beside(struct set *s, size_t i, char *WEAVEC_OWNED k, int rank) {
  for (size_t j = s->n; j > i; j--) {
    s->ranks[j] = s->ranks[j - 1];
    s->keys[j] = s->keys[j - 1];
  }
  s->keys[i] = k;
  s->ranks[i] = rank;
}
void insert_entry(struct set *s, size_t i, char *WEAVEC_OWNED k) {
  for (size_t j = s->n; j != i; j--)
    s->items[j] = s->items[j - 1];
  s->items[i].count = 0;
  s->items[i].key = k;
}
void insert_counting_down(struct set *s, int i, char *WEAVEC_OWNED k) {
  int j = (int)s->n;
  while (j-- > i)
    s->keys[j + 1] = s->keys[j];
  s->keys[j + 1] = k;
}

// Closing one: what is left is the last element.
void remove_at(struct set *s, size_t i) {
  free(s->keys[i]);
  s->keys[i] = NULL;
  for (size_t j = i; j + 1 < s->n; j++)
    s->keys[j] = s->keys[j + 1];
  s->keys[--s->n] = NULL;
}
void remove_then_count(struct set *s, size_t i) {
  free(s->keys[i]);
  s->keys[i] = NULL;
  for (size_t j = i; j < s->n - 1; j++)
    s->keys[j] = s->keys[j + 1];
  s->n--;
  s->keys[s->n] = NULL;
}
void remove_stepping(struct set *s, size_t i) {
  free(s->keys[i]);
  s->keys[i] = NULL;
  size_t j = i;
  while (j + 1 < s->n) {
    j++;
    s->keys[j - 1] = s->keys[j];
  }
  s->keys[j] = NULL;
}

// Amendment 136: the count says that the last one is no element any more, and
// the compiler clears it.
void leaves_last(struct set *s, size_t i) {
  for (size_t j = i; j + 1 < s->n; j++)
    s->keys[j] = s->keys[j + 1];
  s->n--;
}
void leaves_count(struct set *s, size_t i) {
  for (size_t j = i; j + 1 < s->n; j++)
    s->keys[j] = s->keys[j + 1]; // expected-error {{'s->keys[j + 1]' is moved out and still holds the pointer}}
}
// Every other element after the loop is not the one that is left.
void clears_another(struct set *s, size_t i) {
  for (size_t j = i; j + 1 < s->n; j++)
    s->keys[j] = s->keys[j + 1]; // expected-error {{'s->keys[j + 1]' is moved out}}
  s->n--;
  s->keys[s->n - 1] = NULL;
}
void fills_another(struct set *s, size_t i, char *WEAVEC_OWNED k) {
  for (size_t j = s->n; j > i; j--)
    s->keys[j] = s->keys[j - 1]; // expected-error {{'s->keys[j - 1]' is moved out}}
  s->keys[i + 1] = k;
}
void fills_too_late(struct set *s, size_t i, char *WEAVEC_OWNED k) {
  for (size_t j = s->n; j > i; j--)
    s->keys[j] = s->keys[j - 1]; // expected-error {{'s->keys[j - 1]' is moved out}}
  if (!k)
    return;
  s->keys[i] = k;
}
void changes_the_index(struct set *s, size_t i, char *WEAVEC_OWNED k) {
  for (size_t j = s->n; j > i; j--)
    s->keys[j] = s->keys[j - 1]; // expected-error {{'s->keys[j - 1]' is moved out}}
  i = 0;
  s->keys[i] = k;
}
void fills_part(struct set *s, size_t i) {
  for (size_t j = s->n; j > i; j--)
    s->items[j] = s->items[j - 1]; // expected-error {{the owners in 's->items[j - 1]' are moved out}}
  s->items[i].count = 0;
}
// The wrong way round copies one element over all; a step of two leaves many.
void wrong_way(struct set *s, size_t i, char *WEAVEC_OWNED k) {
  for (size_t j = i; j < s->n; j++)
    s->keys[j + 1] = s->keys[j]; // expected-error {{'s->keys[j]' is moved out}}
  s->keys[i] = k;
}
void by_two(struct set *s, size_t i, char *WEAVEC_OWNED k) {
  for (size_t j = s->n; j > i; j -= 2)
    s->keys[j] = s->keys[j - 1]; // expected-error {{'s->keys[j - 1]' is moved out}}
  s->keys[i] = k;
}
// The loop must not end, or release an element, between two turns.
void breaks_between(struct set *s, size_t i, char *WEAVEC_OWNED k, int stop) {
  for (size_t j = s->n; j > i; j--) {
    s->keys[j] = s->keys[j - 1]; // expected-error {{'s->keys[j - 1]' is moved out}}
    if (stop)
      break;
  }
  s->keys[i] = k;
}
void releases(struct set *s, size_t i, char *WEAVEC_OWNED k) {
  for (size_t j = s->n; j > i; j--) {
    free(s->keys[j]);
    s->keys[j] = s->keys[j - 1]; // expected-error {{'s->keys[j - 1]' is moved out}}
  }
  s->keys[i] = k;
}
// (A function that is only given two of the elements to read is no harm,
// amendment 52; one that can reach the array may release what is there twice.)
int before(const char *a, const char *b);
void asks_the_program(struct set *s, char *WEAVEC_OWNED k) {
  size_t j = s->n;
  while (j > 0 && before(k, s->keys[j - 1])) {
    s->keys[j] = s->keys[j - 1];
    j--;
  }
  s->keys[j] = k;
}
int before_in(struct set *s, const char *a, size_t b);
void gives_the_set(struct set *s, char *WEAVEC_OWNED k) {
  size_t j = s->n;
  while (j > 0 && before_in(s, k, j - 1)) {
    s->keys[j] = s->keys[j - 1]; // expected-error {{'s->keys[j - 1]' is moved out}}
    j--;
  }
  s->keys[j] = k;
}
