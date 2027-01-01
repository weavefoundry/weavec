// RFC 0043: a block that is made for an argument of a function with no
// parameter for it, one of `...`, or of a call with too many.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Wno-error=deprecated-non-prototype -Xclang -verify -Xclang -verify-ignore-unexpected=note -Xclang -verify-ignore-unexpected=warning %s
#include <stdio.h>
#include <string.h>
#include <weavec.h>

void log_line(const char *format, ...) __attribute__((format(printf, 1, 2)));

void shows(const char *text) {
  printf("%s\n", strdup(text));       // expected-error {{the result of 'strdup' owns a block and is not kept in an owner}}
  log_line("%d %s", 1, strdup(text)); // expected-error {{the result of 'strdup' owns a block and is not kept in an owner}}
}
