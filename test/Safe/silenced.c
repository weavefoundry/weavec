// RFC 0051 amendment 25: `-w` does not silence the warnings that are errors of
// a safe unit, and a pragma that does is an error where a safe function needs
// them.
// RUN: %weavec_cc -fweavec-safe -fsyntax-only -Xclang -verify %s
// RUN: %weavec_cc -w -fweavec-safe -fsyntax-only -Xclang -verify %s
// RUN: %weavec_cc -w -fsyntax-only %s
#include <stdio.h>
#include <weavec.h>

void as_text(long value) {
  printf("%s\n", value); // expected-error {{format specifies type 'char *' but the argument has type 'long'}}
}
int twice(int i) {
  return i++ + i++; // expected-error {{multiple unsequenced modifications to 'i'}}
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wformat"
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#pragma clang diagnostic ignored "-Wunsequenced"
void hidden(long value) {
  printf("%s\n", value); // expected-error {{a pragma silences '-Wformat' here, whose errors are rules of a safe function [weavec-safe:assumed]}} expected-note {{delete the pragma, or put what needs it in a WEAVEC_GUARDED function}} expected-note {{explains this rule}}
  printf("%s\n", value);
}
int hidden_twice(int i) {
  return i++ + i++; // expected-error {{a pragma silences '-Wunsequenced' here}} expected-note {{delete the pragma}}
}
WEAVEC_GUARDED void log_as(const char *format, int value) {
  printf(format, value);
}
#pragma clang diagnostic pop
