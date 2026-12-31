// RFC 0043 amendment 226: an owner in an array whose index reads memory is
// the same place further on, unless something between may change a number of
// that type; where it may, the error says to keep the index in a local.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
typedef struct Trie { struct Trie *WEAVEC_OWNED kids[26]; bool end; } Trie;
typedef struct Named { struct Named *WEAVEC_OWNED kids[26]; char *WEAVEC_OWNED name; } Named;
typedef struct Table { char *WEAVEC_OWNED at[26]; } Table;
bool any(const Trie *t);
bool any_named(const Named *t);
bool look(Trie *t, const char *WEAVEC_NULL_TERMINATED w);
bool look_named(Named *t, const char *WEAVEC_NULL_TERMINATED w);
// (A character in the index, and nothing between.)
void a1(Table *t, char c) { char *k = t->at[c - 'a']; if (!k) return; if (!*k) { free(k); t->at[c - 'a'] = NULL; } }
void a2(Table *t, const char *WEAVEC_NULL_TERMINATED w) { char *k = t->at[w[0] - 'a']; if (!k) return; if (!*k) { free(k); t->at[w[0] - 'a'] = NULL; } }
// (A `Trie` leads to no `char`: the call leaves `*w` alone.)
bool a3(Trie *t, const char *WEAVEC_NULL_TERMINATED w) {
  if (!*w) { bool had = t->end; t->end = false; return had; }
  Trie *k = t->kids[*w - 'a'];
  if (!k || !a3(k, w + 1)) return false;
  if (!any(k)) { free(k); t->kids[*w - 'a'] = NULL; }
  return true;
}
bool a4(Named *t, const char *WEAVEC_NULL_TERMINATED w) {
  const int i = *w - 'a';
  Named *k = t->kids[i];
  if (!k || !look_named(k, w + 1)) return false;
  if (!any_named(k)) { free(k->name); free(k); t->kids[i] = NULL; }
  return true;
}
// (A `Named` leads to `char`: `*w` may be another afterwards.)
bool b1(Named *t, const char *WEAVEC_NULL_TERMINATED w) {
  // expected-error@+2 {{'t->kids[*w - 'a']' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  // CHECK: :[[@LINE+1]]:{{.*}}: note: the function assigns it again further on, but '*w - 'a'' may give another index there: keep the index in a local, and use it in both
  Named *k = t->kids[*w - 'a'];
  // expected-error@+1 {{returning while 'k' may still own its block, when 'look_named(k, w + 1)' is false [weavec-safe:owner-leak]}}
  if (!k || !look_named(k, w + 1)) return false;
  if (!any_named(k)) { free(k->name); free(k); t->kids[*w - 'a'] = NULL; }
  // expected-error@+1 {{returning while 'k' may still own its block, when 'any_named(k)' is true [weavec-safe:owner-leak]}}
  return true;
}
// (Another character is another place.)
void b2(Table *t, char c) {
  // expected-error@+1 {{'t->at[c - 'a']' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  char *k = t->at[c - 'a'];
  free(k);
  t->at[c - 'A'] = NULL;
}
