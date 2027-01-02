// RFC 0041 amendment 26: a safe function passes its variadic arguments on,
// all together, to what reads them by the function's own printf format, which
// its `format` attribute names; and it calls such a function, whose arguments
// Clang checks. The list is started, read once and ended on every path.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// (RFC 0041 amendment 48.)
// RUN: %weavec_cc -fno-builtin -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <weavec.h>
#define FORMAT const char *WEAVEC_NULL_TERMINATED
#define PRINTF(f, a) __attribute__((format(printf, f, a)))

struct text { char *WEAVEC_COUNTED_BY(cap) data; size_t cap, used; };

PRINTF(1, 0) static void vmessage(FORMAT format, va_list args) {
  va_list again;
  va_copy(again, args);
  int n = vsnprintf(NULL, 0, format, again);
  va_end(again);
  if (n > 0)
    vfprintf(stderr, format, args);
}
PRINTF(1, 2) static void message(FORMAT format, ...) {
  va_list args;
  va_start(args, format);
  vmessage(format, args);
  va_end(args);
}
_Noreturn PRINTF(1, 2) static void die(FORMAT format, ...) {
  va_list args;
  va_start(args, format);
  vfprintf(stderr, format, args);
  exit(1);
}
PRINTF(2, 3) static int append(struct text *t, FORMAT format, ...) {
  va_list args;
  va_start(args, format);
  int n = vsnprintf(t->data + t->used, t->cap - t->used, format, args);
  va_end(args);
  if (n < 0 || (size_t)n >= t->cap - t->used)
    return -1;
  t->used += (size_t)n;
  return n;
}
PRINTF(2, 3) static void quiet(int level, FORMAT format, ...) {
  va_list args;
  if (level > 2)
    return;
  va_start(args, format);
  vfprintf(stderr, format, args);
  va_end(args);
  va_start(args, format);
  vfprintf(stdout, format, args);
  va_end(args);
}
void use(struct text *t, int n, FORMAT name) {
  message("%d files in %s\n", n, name);
  quiet(1, "%s\n", name);
  if (append(t, "%s: %d\n", name, n) < 0)
    die("too long: %s\n", name);
}

// A call's arguments are the format's.
void wrong(struct text *t, int n) {
  message("%s\n", n);  // expected-error {{format specifies type 'char *' but the argument has type 'int'}}
  append(t, "%d %d", n); // expected-error {{more '%' conversions than data arguments}}
}

// Arguments that nothing describes are not started, nor passed.
static void plain(FORMAT format, ...) {
  va_list args;
  va_start(args, format); // expected-error {{a safe function cannot read its variadic arguments [weavec-safe:variadic]}}
  va_end(args);
}
void calls_plain(int n) {
  plain("%d", n); // expected-error {{'plain' is variadic, and nothing says what it reads [weavec-safe:variadic]}}
}
PRINTF(1, 2) static void reads(FORMAT format, ...) {
  va_list args;
  va_start(args, format);
  int n = va_arg(args, int); // expected-error {{a safe function cannot read its variadic arguments [weavec-safe:variadic]}}
  (void)n;
  va_end(args);
}
// Another format than the one the arguments were checked against.
PRINTF(1, 2) static void other(FORMAT format, ...) {
  va_list args;
  va_start(args, format);
  vprintf("%s %s", args); // expected-error {{'vprintf' reads the arguments by a format that is not this function's own [weavec-safe:variadic]}}
  va_end(args);
}
PRINTF(1, 2) static void moved(FORMAT format, ...) {
  va_list args;
  va_start(args, format);
  format++;
  vprintf(format, args); // expected-error {{'vprintf' reads the arguments by a format that is not this function's own [weavec-safe:variadic]}}
  va_end(args);
}
static void given(FORMAT format, va_list args) {
  vprintf(format, args); // expected-error {{'format' is a format, and nothing compares it with the arguments that the callers of 'given' give [weavec-safe:variadic]}}
}
// Read twice, read before it starts, read in a loop, not ended, ended twice.
PRINTF(1, 2) static void twice(FORMAT format, ...) {
  va_list args;
  va_start(args, format);
  int n = vsnprintf(NULL, 0, format, args);
  char *WEAVEC_OWNED text = malloc((size_t)n + 1);
  if (text != NULL)
    vsnprintf(text, (size_t)n + 1, format, args); // expected-error {{'args' may have been read already, which leaves it without a value [weavec-safe:variadic]}}
  free(text);
  va_end(args);
}
PRINTF(2, 3) static void maybe(int n, FORMAT format, ...) {
  va_list args;
  // (Clang says so too where a 'va_list' is no array: on arm64.)
  if (n > 0) // expected-error 0-1 {{variable 'args' is used uninitialized whenever 'if' condition is false}}
    va_start(args, format);
  vprintf(format, args); // expected-error {{'args' may not be started where it is read [weavec-safe:variadic]}}
  va_end(args);
}
PRINTF(2, 3) static void repeat(int n, FORMAT format, ...) {
  va_list args;
  va_start(args, format);
  while (n-- > 0)
    vprintf(format, args); // expected-error {{'args' may have been read already, which leaves it without a value [weavec-safe:variadic]}}
  va_end(args);
}
PRINTF(2, 3) static int open_list(int n, FORMAT format, ...) {
  va_list args;
  va_start(args, format); // expected-error {{'args' may not be ended when the function returns [weavec-safe:variadic]}}
  if (vprintf(format, args) < n)
    return 1;
  va_end(args);
  return 0;
}
PRINTF(1, 0) static void ends(FORMAT format, va_list args) {
  vprintf(format, args);
  va_end(args); // expected-error {{'args' is ended by the function that did not start it [weavec-safe:variadic]}}
}
// Given to what does not say how it reads it, or to what nothing checks.
void unknown(va_list args);
PRINTF(1, 2) static void leaves(FORMAT format, ...) {
  va_list args;
  va_start(args, format);
  unknown(args); // expected-error {{'args' is used, and nothing says that it is read by this function's format [weavec-safe:variadic]}}
  va_end(args);
}
PRINTF(1, 0) static void both(FORMAT format, va_list args) {
  unknown(args); // expected-error {{'args' is used, and nothing says that it is read by this function's format [weavec-safe:variadic]}}
  vprintf(format, args);
}
PRINTF(2, 3) static void logs(int level, FORMAT format, ...) {
  va_list args;
  va_start(args, format);
  vsyslog(level, format, args); // expected-error {{nothing checks what 'vsyslog' reads from its 'va_list' [weavec-safe:variadic]}}
  va_end(args);
}
