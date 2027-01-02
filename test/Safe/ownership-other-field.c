// RFC 0043 amendment 162: a local took a member's block, and another member of
// what a reference leads to is assigned before that one is: it is still the
// same member.
// RUN: %weavec_cc -std=gnu11 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct token {
  char *WEAVEC_OWNED handle;
  char *WEAVEC_OWNED suffix;
  struct token *next;
};
struct token *peek(int s);

int both(int s) {
  char *handle = NULL, *suffix = NULL;
  struct token *token = peek(s);
  if (s) {
    handle = token->handle;
    suffix = token->suffix;
    token->handle = NULL;
    token->suffix = NULL;
  }
  free(handle);
  free(suffix);
  return 1;
}
int the_other_order(int s) {
  struct token *token = peek(s);
  char *handle = token->handle;
  char *suffix = token->suffix;
  token->suffix = NULL;
  token->handle = NULL;
  free(handle);
  free(suffix);
  return 1;
}

// The same member by another name, or a member on the way there.
int another_token(int s) {
  struct token *token = peek(s);
  struct token *other = peek(s + 1);
  char *suffix = token->suffix;
  free(other->suffix);
  other->suffix = NULL;
  token->suffix = NULL;
  free(suffix); // expected-error {{'suffix' is given up while 'token->suffix' still owns its block}}
  return 1;
}
int cleared_not(int s) {
  struct token *token = peek(s);
  char *suffix = token->suffix; // expected-error {{'token->suffix' is moved out and still holds the pointer}}
  free(token->handle);
  token->handle = NULL;
  free(suffix);
  return 1;
}
