// RFC 0043, amendment 262: a function is given to a pointer whose type says that
// it takes a block over, or returns one: the fix is on the function, if what its
// body does agrees. RFC 0061, amendment 59: one that returns its parameter hands
// it on, as its sibling does that makes a new block.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix table.c -- | FileCheck %s --check-prefix=TABLE
// RUN: cd %t && FileCheck %s --check-prefix=WRITTEN < table.c
// RUN: cd %t && %weavec_cc table.c -o x && ./x
// RUN: cd %t && %weavec fix steps.c -- | FileCheck %s --check-prefix=STEPS
// RUN: cd %t && FileCheck %s --check-prefix=STEPPED < steps.c
// RUN: cd %t && %weavec_cc steps.c -o y && ./y
// TABLE: 0 after
// WRITTEN: static char *WEAVEC_OWNED copy(const char *text)
// WRITTEN: static void drop(char *WEAVEC_OWNED block)
// STEPS: 0 after
// STEPPED: static char *WEAVEC_OWNED upper(char *WEAVEC_OWNED line)
// STEPPED: static char *WEAVEC_OWNED first(char *WEAVEC_OWNED line)
//--- table.c
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct ops {
  char *WEAVEC_OWNED (*make)(const char *);
  void (*take)(char *WEAVEC_OWNED);
};
static char *copy(const char *text) { return strdup(text); }
static void drop(char *block) { free(block); }
static const struct ops ops = {copy, drop};
int main(void) {
  char *text = ops.make("ab");
  if (text)
    ops.take(text);
  return 0;
}
//--- steps.c
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
struct step {
  char *(*apply)(char *line);
};
static char *upper(char *line) {
  for (char *at = line; *at; ++at)
    *at = (char)toupper((unsigned char)*at);
  return line;
}
static char *first(char *line) {
  char *word = strndup(line, strcspn(line, " "));
  free(line);
  return word;
}
static const struct step steps[] = {{upper}, {first}};
int main(void) {
  char *line = strdup("ab cd");
  for (int i = 0; line != NULL && i < 2; ++i)
    line = steps[i].apply(line);
  int bad = line == NULL || strcmp(line, "AB") != 0;
  free(line);
  return bad;
}
