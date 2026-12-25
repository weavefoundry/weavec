// RFC 0041 amendment 22: a safe function that no other file is told of
// returns what it borrows without WEAVEC_LIFETIMEBOUND: the compiler reads it
// from the body, for its callers as well. One a header declares says so.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include "Inputs/returned.h"
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

#define TEXT const char *WEAVEC_NULL_TERMINATED
static const char *kept;

const char *skip(TEXT text) {
  while (*text == ' ')
    text++;
  return text;
}
// Through another function, defined before or after it.
static const char *after(TEXT end);
static const char *next_line(TEXT text) {
  const char *end = strchr(text, '\n');
  return end ? after(end) : skip(text);
}
static const char *after(TEXT end) { return skip(end + 1); }
// Of two parameters, the one it returns.
static const char *base(TEXT path, TEXT set) {
  const char *at = strpbrk(path, set);
  return at ? at : path;
}

int fine(TEXT text) {
  char *copy = strdup(text);
  if (!copy)
    return 0;
  int c = *next_line(copy);
  free(copy);
  return c;
}
int stale(TEXT text) {
  char *copy = strdup(text);
  if (!copy)
    return 0;
  const char *line = next_line(copy);
  free(copy);
  return *line; // expected-error {{'line' points into what 'copy' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int other_released(TEXT text) {
  char *set = strdup("/:");
  if (!set)
    return 0;
  const char *at = base(text, set);
  free(set);
  return *at;
}
void keeps(TEXT text) {
  kept = next_line(text); // expected-error {{'text' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
}
// Its callers in this file see the body; those of the header do not.
const char *same(const char *p) {
  return p; // expected-error {{'p' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
}
const char *or_none(const char *p, int n) {
  return n ? p : "none";
}

struct entry { struct entry *WEAVEC_OWNED next; char *WEAVEC_OWNED name; int v; };
void entry_free(struct entry *WEAVEC_OWNED e);
static struct entry *find(struct entry *list, TEXT name) {
  for (struct entry *e = list; e; e = e->next)
    if (e->name && strcmp(e->name, name) == 0)
      return e;
  return NULL;
}
void rename_it(struct entry *list, TEXT from, TEXT to) {
  struct entry *e = find(list, from);
  if (!e)
    return;
  free(e->name);
  e->name = strdup(to);
}
int find_stale(struct entry *WEAVEC_OWNED list, TEXT name) {
  struct entry *e = find(list, name);
  entry_free(list);
  return e ? e->v : 0; // expected-error {{'e' points into what 'list' owned before it was moved to 'entry_free' [weavec-safe:stale-borrow]}}
}
