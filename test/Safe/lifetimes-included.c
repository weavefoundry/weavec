// RFC 0041 amendment 33: what a function returns of its parameter is read from
// its body in a source file that is included too, and for a `static` one in a
// header.
// RUN: split-file %s %t
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %t/all.c

//--- part.h
#include <ctype.h>
#include <weavec.h>
static const char *skip(const char *p) {
  while (isspace((unsigned char)*p))
    p++;
  return p;
}
// (Any file may call this one.)
const char *skip_all(const char *p) {
  return skip(p); // expected-error {{'p' is borrowed for this call and cannot be returned [weavec-safe:escape]}}
}

//--- part.c
#include "part.h"
const char *skip_two(const char *p) { return skip(skip(p)); }

//--- all.c
#include "part.c"
#include <stdlib.h>
int last(void) {
  char *text = calloc(1, 8);
  if (!text)
    return 0;
  const char *at = skip_two(text);
  free(text);
  return *at; // expected-error {{'at' points into what 'text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
}
