// RFC 0043 amendments 181 and 182: a pointer whose block is gone may be given
// to a call that sets it again; and one that a library function sets points
// into its argument.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct map;
const char *map_find(const struct map *m WEAVEC_LIFETIMEBOUND, const char *k);
void map_remove(struct map *m, const char *k);
size_t map_next(const struct map *m, size_t it, const char *WEAVEC_BORROWED *v);

void set_again(struct map *m) {
  const char *v = map_find(m, "location");
  size_t it = 0;
  if (v) {
    puts(v);
    map_remove(m, "location");
  }
  while ((it = map_next(m, it, &v)))
    puts(v);
}

void not_set(struct map *m) {
  const char *v = map_find(m, "location");
  map_remove(m, "location");
  if (v)
    puts(v); // expected-error {{'v' was taken from 'm' before the call to 'map_remove'}}
}

long number(const char *in) {
  char *s = strdup(in), *end;
  if (!s)
    return 0;
  long v = strtol(s, &end, 10);
  free(s);
  if (*end) // expected-error {{'end' points into what 's' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    return -1;
  return v;
}

struct parser {
  char *WEAVEC_OWNED text;
};
long member(struct parser *p, const char *next) {
  char *end;
  if (!p->text)
    return 0;
  long v = strtol(p->text, &end, 10);
  free(p->text);
  p->text = strdup(next);
  return *end ? -1 : v; // expected-error {{'end' points into what 'p->text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}

void words(const char *in) {
  char *s = strdup(in), *save = NULL;
  if (!s)
    return;
  char *t = strtok_r(s, ",", &save);
  if (t)
    puts(t);
  free(s);
  t = strtok_r(NULL, ",", &save); // expected-error {{'save' points into what 's' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  if (t)
    puts(t);
}

void separated(const char *in) {
  char *s = strdup(in);
  if (!s)
    return;
  char *p = s;
  char *t = strsep(&p, ",");
  if (t)
    puts(t);
  free(s);
  t = strsep(&p, ","); // expected-error {{'p' points into what 's' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}

long sum(const char *in) {
  char *s = strdup(in), *p, *t, *end, *save;
  long all = 0;
  if (!s)
    return 0;
  for (t = strtok_r(s, ",", &save); t; t = strtok_r(NULL, ",", &save)) {
    all += strtol(t, &end, 10);
    if (*end)
      break;
  }
  p = s;
  while (*p) {
    all += strtol(p, &p, 10);
    if (*p)
      ++p;
  }
  free(s);
  return all;
}
