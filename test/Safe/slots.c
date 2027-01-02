// RFC 0041 amendment 28: a local array of pointers is local pointers: a
// borrowed pointer may be stored in it, and what is read from it, by any
// pointer into it, is borrowed from what was stored there.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <string.h>
#include <weavec.h>

const char *kept;
int count(const char *WEAVEC_BORROWED const *WEAVEC_NULL_TERMINATED v);
char **first(char *WEAVEC_BORROWED *v WEAVEC_LIFETIMEBOUND);
void keep(const char *const *WEAVEC_ESCAPES v);

// Stored, read and passed on.
int fields(char *line) {
  char *cols[8];
  int n = 0;
  char *save = NULL;
  for (char *t = strtok_r(line, ",", &save); t && n < 8; t = strtok_r(NULL, ",", &save))
    cols[n++] = t;
  return n > 1 && strcmp(cols[0], cols[1]) == 0;
}
int joined(const char *prefix, const char *name) {
  const char *parts[] = {prefix, name, NULL};
  return count(parts) + count((const char *const[]){name, NULL});
}
void two(char *line) {
  char *grid[2][2] = {{line}};
  grid[1][0] = grid[0][0];
}
void references(char **v) {
  char *cols[2];
  cols[0] = v[0];
  kept = cols[0];
}

// What is read from it is borrowed.
void loaded(char *line) {
  char *cols[8];
  cols[0] = line;
  kept = cols[0]; // expected-error {{'line' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  kept = *cols; // expected-error {{'line' is borrowed}}
}
void by_a_cursor(char *line) {
  char *cols[8] = {line};
  for (char **c = cols; c < cols + 1; c++)
    kept = *c; // expected-error {{'line' is borrowed}}
}
void by_a_call(char *line) {
  char *cols[1] = {line};
  kept = *first(cols); // expected-error {{'line' is borrowed}}
}
void by_an_address(char *line) {
  char *p = line;
  char **q = &p;
  kept = *q; // expected-error {{'line' is borrowed}}
}
void twice_removed(char *line) {
  char *p = line;
  char **q[1] = {&p};
  kept = **q; // expected-error {{'line' is borrowed}}
}
void in_two(char *line) {
  char *grid[2][2] = {{line}};
  kept = grid[1][0]; // expected-error {{'line' is borrowed}}
}
void kept_by_a_call(const char *name) {
  const char *parts[] = {name, NULL};
  keep(parts); // expected-error {{'name' is borrowed}}
  keep((const char *const[]){name, NULL}); // expected-error {{'name' is borrowed}}
}

// One that outlives the call, or is in a struct whose field does not say so.
void outlives(char *line) {
  static char *cols[2];
  cols[0] = line; // expected-error {{'line' is borrowed}}
}
struct box { const char *v[2]; };
void in_a_struct(const char *a) {
  struct box b = {{a, NULL}}; // expected-error {{'a' is borrowed}}
  (void)b.v[0];
}
