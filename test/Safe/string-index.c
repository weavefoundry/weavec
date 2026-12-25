// RFC 0042 amendment 26: `string-index` accepts an index, a step by a
// variable and a step back where the function has the string's length (its
// `strlen`, with the string not changed since), and a step to where a
// library call stopped in the same string (`strcspn`). Under found bounds
// (RFC 0056 amendment 40) the rest is checked when it runs.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe %s
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -fweavec-safe-bounds=declared -ferror-limit=0 -Xclang -verify=expected,declared -Xclang -verify-ignore-unexpected=note %s
#include <stddef.h>
#include <string.h>
#include <weavec.h>
#define STRING const char *WEAVEC_NULL_TERMINATED

size_t trimmed(STRING text) {
  while (*text == ' ')
    text++;
  const char *end = text + strlen(text);
  while (end > text && end[-1] == ' ')
    end--;
  return (size_t)(end - text);
}
size_t trimmed_by_length(STRING text) {
  while (*text == ' ')
    text++;
  size_t n = strlen(text);
  while (n > 0 && text[n - 1] == ' ')
    n--;
  return n;
}
int has_suffix(STRING s, STRING suffix) {
  size_t n = strlen(s), k = strlen(suffix);
  return n >= k && strcmp(s + n - k, suffix) == 0;
}
int ends_line(STRING s) {
  s++;
  return *s != 0 && s[strlen(s) - 1] == '\n';
}
int fields(STRING s) {
  int n = 0;
  while (*s) {
    s += strspn(s, " ");
    size_t word = strcspn(s, " ");
    n += word != 0;
    s += word;
  }
  return n;
}
int each(STRING s) {
  int n = 0;
  for (; *s; s++) {
    size_t left = strlen(s);
    n += s[left / 2] == 'x';
  }
  return n;
}

// The same steps with another string's length, or none.
char at(STRING s, size_t i) { return s[i]; } // expected-error {{[weavec-safe:string-index]}}
STRING another(STRING s WEAVEC_LIFETIMEBOUND, STRING t) {
  return s + strlen(t); // expected-error {{[weavec-safe:string-index]}}
}
STRING accepts(STRING s WEAVEC_LIFETIMEBOUND, STRING t) {
  return s + strspn(t, s); // expected-error {{[weavec-safe:string-index]}}
}
STRING before(STRING s WEAVEC_LIFETIMEBOUND) {
  return s - strcspn(s, ","); // expected-error {{[weavec-safe:string-index]}}
}
STRING after(STRING s WEAVEC_LIFETIMEBOUND) {
  size_t n = strcspn(s, ",");
  n++;
  return s + n; // expected-error {{[weavec-safe:string-index]}}
}
char moved(STRING s) {
  size_t n = strlen(s);
  s++;
  return s[n]; // expected-error {{[weavec-safe:string-index]}}
}
int moved_in_loop(STRING s) {
  size_t n = strlen(s);
  int sum = 0;
  while (*s) {
    sum += s[n]; // expected-error {{[weavec-safe:string-index]}}
    s++;
  }
  return sum;
}
char other_end(STRING s, STRING t, int c) {
  const char *end = s + strlen(s);
  if (c)
    end = t;
  return end[-1]; // expected-error {{[weavec-safe:string-index]}}
}
void replace(const char **place, STRING WEAVEC_ESCAPES with) { *place = with; }
char through_address(STRING s, STRING WEAVEC_ESCAPES t) {
  const char *p = s;
  size_t n = strlen(p);
  replace(&p, t);
  // declared-error@+1 {{[weavec-safe:index-single]}}
  return p[n]; // expected-error {{[weavec-safe:string-index]}}
}
