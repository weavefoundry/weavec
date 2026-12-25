// RFC 0056 amendment 40: a declared string that is indexed or stepped by a
// variable, or backward, has a found bound: its object's, or, with no record,
// its own end. One stepped by constants, or measured by strlen, asks nothing.
// RUN: %weavec_cc -O2 -fweavec-safe -Rpass=weavec-safe %s -o %t.fast 2>&1 | FileCheck %s --check-prefix=REMARK
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.plain
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-checks=verify %s -o %t.verify
// RUN: %t.fast "a bc  def" | FileCheck %s --check-prefix=OK --implicit-check-not=weavec:
// RUN: %t.full "a bc  def" | FileCheck %s --check-prefix=OK --implicit-check-not=weavec:
// RUN: %t.plain "a bc  def" | FileCheck %s --check-prefix=OK --implicit-check-not=weavec:
// RUN: %t.verify "a bc  def" 2>&1 | FileCheck %s --check-prefix=OK --implicit-check-not=weavec:
// RUN: not --crash %t.fast "a bc  def" 3 100 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: not --crash %t.full "a bc  def" 3 100 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: not --crash %t.fast "a bc  def" 3 100 heap 2>&1 | FileCheck %s --check-prefix=PAST
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

// REMARK-DAG: remark: the bound of 't' is found when 'words' runs
__attribute__((noinline)) static int words(const char *WEAVEC_NULL_TERMINATED t) {
  int n = 0;
  for (;;) {
    t += strspn(t, " ");
    if (*t == 0)
      return n;
    t += strcspn(t, " ");
    n++;
  }
}

// REMARK-DAG: remark: the bound of 's' is found when 'at' runs
__attribute__((noinline)) static int at(const char *WEAVEC_NULL_TERMINATED s, int i) {
  // PAST: weavec: pointer-out-of-bounds at {{.*}}found-bounds-string.c:[[#@LINE+1]]:10: read of 1 byte
  return s[i];
}

struct entry { const char *WEAVEC_NULL_TERMINATED name; };
// REMARK-DAG: remark: the bound of 'e->name' is found when 'length' runs
__attribute__((noinline)) static int length(const struct entry *e) {
  int i = 0;
  while (e->name[i] != 0)
    i++;
  return i;
}

// A step back from the end.
__attribute__((noinline)) static int trailing(const char *WEAVEC_NULL_TERMINATED s) {
  const char *end = s;
  int n = 0;
  while (*end)
    end++;
  while (end != s && end[-1] == 'f') {
    end--;
    n++;
  }
  return n;
}

// REMARK-NOT: when 'measured' runs
__attribute__((noinline)) static int measured(const char *WEAVEC_NULL_TERMINATED s) {
  const size_t n = strlen(s);
  int spaces = 0;
  for (size_t i = 0; i < n; i++)
    spaces += s[i] == ' ';
  return spaces;
}
// REMARK-NOT: when 'stepped' runs
__attribute__((noinline)) static int stepped(const char *WEAVEC_NULL_TERMINATED s) {
  int spaces = 0;
  for (; *s; s++)
    spaces += *s == ' ';
  return spaces;
}

int main(int argc, char **argv) {
  if (argc < 2)
    return 1;
  const char *WEAVEC_NULL_TERMINATED text = argv[1];
  if (argc > 3) {
    char *copy = strdup(text);
    if (copy == NULL)
      return 1;
    int seen = 0;
    if (argc > 4)
      seen = at(copy, atoi(argv[2])) + at(copy, atoi(argv[3]));
    else
      seen = at(text, atoi(argv[2])) + at("literal", atoi(argv[3]));
    free(copy);
    return seen;
  }
  const struct entry e = {text};
  // OK: 3 98 9 1 3 3
  printf("%d %d %d %d %d %d\n", words(text), at(text, 2), length(&e),
         trailing(text), measured(text), stepped(text));
  // No record holds the C library's own text: the string's end is its bound.
  const struct entry message = {strerror(ENOENT)};
  // OK: 1
  printf("%d\n", length(&message) > 5);
  return 0;
}
