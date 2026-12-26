// RFC 0054 amendment 25: a tag that no member is for, as in clox's `nil`, may
// come with any plain member: nothing reads it.
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -O2 -DRUN %s -o %t && %t | FileCheck %s
#include <stdbool.h>
#include <stdio.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

enum kind { NIL, BOOL, NUMBER, TEXT };
struct value {
  enum kind type;
  union {
    bool boolean WEAVEC_WHEN(BOOL);
    double number WEAVEC_WHEN(NUMBER);
    const char *text WEAVEC_WHEN(TEXT);
  } as WEAVEC_TAGGED_BY(type);
};
static struct value nil(void) {
  return (struct value){.type = NIL, .as = {.number = 1.5}};
}
int main(void) {
  struct value v = nil();
  v.type = TEXT;
  if (v.type == TEXT)
    puts(v.as.text ? "bytes" : "null"); // CHECK: null
}

#ifndef RUN
struct value wrong(double n) {
  return (struct value){.type = TEXT, .as = {.number = n}}; // expected-error {{'number' is initialized while 'type' is 3 [weavec-safe:union-pointer]}}
}
struct value pointer(const char *WEAVEC_ESCAPES t) {
  return (struct value){.type = NIL, .as = {.text = t}}; // expected-error {{'text' is initialized while 'type' is 0 [weavec-safe:union-pointer]}}
}
#endif
