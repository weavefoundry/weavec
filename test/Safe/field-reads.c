// RFC 0042 amendment 29: the address of a pointer field, or an array of
// pointers that is a field, may be given to a parameter that only reads the
// pointer, and to a library function that stores the end of a string there.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -DRUN %s -o %t && %t
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe -DRUN %s -o %t && %t
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <weavec.h>

struct command {
  char *words[4];
  int count;
  char *WEAVEC_OWNED block;
};
struct parser {
  const char *WEAVEC_NULL_TERMINATED text;
  char *at;
};

static size_t length(char *const *words, int count) {
  size_t all = 0;
  for (int i = 0; i < count; i++)
    all += strlen(words[i]);
  return all;
}
static double number(struct parser *p) { return strtod(p->at, &p->at); }

void run(struct command *c) {
  execvp(c->words[0], c->words);
}

#ifndef RUN
void change(char *WEAVEC_NULL_TERMINATED *words);
void take(char *const *words);
void refused(struct command *c) {
  change(c->words); // expected-error {{[weavec-safe:field-address]}}
  take(&c->block);  // expected-error {{[weavec-safe:field-address]}}
}
#endif

int main(void) {
  static char one[] = "one", three[] = "three";
  struct command c = {.words = {one, three}, .count = 2};
  static char numbers[] = "1.5 20 x";
  struct parser p = {.text = numbers, .at = numbers};
  double sum = number(&p) + number(&p);
  return length(c.words, c.count) == 8 && sum == 21.5 && *p.at == ' ' ? 0 : 1;
}
