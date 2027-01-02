// RFC 0043 amendment 28: a local struct that borrows is followed through the
// local pointers to it.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct view { const char *WEAVEC_BORROWED at; int n; };
void keep(struct view *v, const char *WEAVEC_ESCAPES text);
int use(const struct view *v);

int read(char *WEAVEC_OWNED text) {
  struct view l = {.at = text};
  struct view *p = &l;
  free(text);
  return *p->at; // expected-error {{'l.at' points into what 'text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int stored(char *WEAVEC_OWNED text) {
  struct view l = {0};
  struct view *p = &l;
  p->at = text;
  free(text);
  return *l.at; // expected-error {{'l.at' points into what 'text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int given(char *WEAVEC_OWNED text) {
  struct view l = {0};
  struct view *p = &l;
  keep(p, text);
  free(text);
  return use(p); // expected-error {{'l' points into what 'text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int either(char *WEAVEC_OWNED text, int c) {
  struct view l = {.at = ""}, m = {.at = ""};
  struct view *p = c ? &l : &m;
  p->at = text;
  free(text);
  return *m.at; // expected-error {{'m.at' points into what 'text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int either_read(char *WEAVEC_OWNED text, int c) {
  struct view l = {.at = ""}, m = {.at = text};
  struct view *p = c ? &l : &m;
  free(text);
  return *p->at; // expected-error {{points into what 'text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
int walked(char *WEAVEC_OWNED text) {
  struct view all[2] = {{.at = ""}, {.at = text}};
  int sum = 0;
  free(text);
  for (struct view *p = all; p < all + 2; p++)
    sum += *p->at; // expected-error {{points into what 'text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return sum;
}
int copied(char *WEAVEC_OWNED text) {
  struct view l = {.at = text};
  struct view *p = &l;
  struct view m = *p;
  free(text);
  return *m.at; // expected-error {{'m.at' points into what 'text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
// Stored in memory, it is followed by its own name.
struct holder { struct view *WEAVEC_BORROWED v; };
int held(char *WEAVEC_OWNED text) {
  struct view l = {.at = text};
  struct holder h = {.v = &l};
  free(text);
  return h.v->n + *l.at; // expected-error {{'l.at' points into what 'text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}

// A new value through the pointer is a new value.
int again(char *WEAVEC_OWNED text) {
  struct view l = {.at = text};
  struct view *p = &l;
  int sum = use(p);
  p->at = "";
  free(text);
  sum += *l.at + use(p);
  *p = (struct view){.at = "x"};
  return sum + *p->at;
}
int all_again(void) {
  struct view all[2] = {{.at = "a"}, {.at = "b"}};
  int sum = 0;
  for (struct view *p = all; p < all + 2; p++) {
    char *WEAVEC_OWNED text = strdup("text");
    if (!text)
      return -1;
    const char *kept = p->at;
    sum += use(p) + *kept;
    free(text);
  }
  return sum;
}
