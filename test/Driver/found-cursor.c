// RFC 0056 amendment 49: a cursor over structs that declares nothing stops
// where its end is stored, and the report names the declarations.
// `weavec fix --bounds` writes `WEAVEC_ENDED_BY` from the test that one
// function makes, though another moves the cursor; it makes an end of the
// field it names too. (Amendment 75: the struct is in a header, whose other
// readers do not see that this file steps the member.)
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec_cc -O1 tokens.c -o before && not --crash ./before 2>&1 | FileCheck tokens.c --check-prefix=BEFORE
// RUN: cd %t && %weavec fix --bounds tokens.c -- -O1 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/tokens.h
// RUN: cd %t && %weavec_cc -O1 tokens.c -o after && ./after | FileCheck tokens.c --check-prefix=AFTER
// RUN: cd %t && not --crash ./after past 2>&1 | FileCheck tokens.c --check-prefix=PAST
// FIX: weavec: fix: round 1: 1 edit in 1 file (1 certain, 0 likely); no bounds found after
// FIXED: const struct token *WEAVEC_ENDED_BY(end) WEAVEC_BORROWED cur;

//--- tokens.h
#include <weavec.h>
WEAVEC_SAFE_FILE

struct token {
  int kind, value;
};

struct parser {
  const struct token *WEAVEC_BORROWED cur;
  const struct token *WEAVEC_BORROWED end;
};

//--- tokens.c
#include "tokens.h"
#include <stdio.h>
#include <stdlib.h>
WEAVEC_SAFE_FILE

static int peek(const struct parser *p) {
  return p->cur < p->end ? p->cur->kind : -1;
}

// (The step is stored before the token is read.)
// PAST: weavec: bounds-conversion at tokens.c:[[@LINE+1]]:{{[0-9]+}}: {{0x[0-9a-f]+}} is outside the object it was made from
static int next(struct parser *p) { return p->cur++->value; }

int main(int argc, char **argv) {
  struct token *tokens = calloc(3, sizeof *tokens);
  if (tokens == NULL)
    return 1;
  for (int i = 0; i < 3; ++i)
    tokens[i] = (struct token){.kind = i, .value = i * i};
  // BEFORE: weavec: bounds-conversion at tokens.c:[[@LINE+2]]:{{[0-9]+}}: needs 8 bytes at
  // BEFORE: bounds of the pointer at {{0x[0-9a-f]+}}; if it is meant as an end, declare it 'WEAVEC_COUNTED_BY(0)', or 'WEAVEC_ENDED_BY(end)' the pointer that moves to it
  struct parser p = {.cur = tokens, .end = tokens + 3};
  int sum = 0;
  while (peek(&p) >= 0)
    sum += next(&p);
  if (argc > 1)
    sum += next(&p);
  // AFTER: sum 5
  printf("sum %d\n", sum);
  free(tokens);
  return 0;
}
