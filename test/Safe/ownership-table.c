// RFC 0043 §5 rule 3, RFC 0061 amendment 11: a call through a function pointer
// may change every owner below what it is given, unless the pointer's type
// says 'const'; the errors say where to write it.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdlib.h>
#include <weavec.h>

struct entry {
  char *WEAVEC_OWNED name;
  struct entry *WEAVEC_OWNED next;
  int n;
};
struct command {
  const char *name;
  int (*run)(struct entry *e);
  int (*look)(const struct entry *e);
};

int kept(struct entry *head, const struct command *c) {
  const char *n = head->name;
  int s = c->run(head);
  // CHECK: :[[@LINE+3]]:{{[0-9]+}}: error: 'n' was taken from 'head' before the call to 'c->run', which may release or replace what 'head' owns
  // CHECK: :[[@LINE-8]]:{{[0-9]+}}: note: choice: declare it 'int (*run)(struct entry *WEAVEC_PRESERVES e)', if each function that it is given releases nothing of it; or take 'n' again after the call, or declare the parameter 'const struct entry *' in the type of 'c->run' and in the functions it is given if 'c->run' changes no owner
  // CHECK-NOT: {{'weavec fix' applies}}
  return s + (n ? n[0] : 0); // expected-error {{'n' was taken from 'head' before the call to 'c->run'}}
}
int again(struct entry *head, const struct command *c) {
  int s = c->run(head);
  const char *n = head->name;
  return s + (n ? n[0] : 0);
}
int looks(struct entry *head, const struct command *c) {
  const char *n = head->name;
  int s = c->look(head);
  return s + (n ? n[0] : 0);
}
int promised(const struct entry *head, const struct command *c) {
  if (!head->next)
    return 0;
  // CHECK: :[[@LINE+2]]:{{[0-9]+}}: error: 'head->next' is reached through a pointer to const, and 'c->run' may change
  // CHECK: note: take the parameter without 'const' if the function changes its owners, or declare the parameter 'const struct entry *' in the type of 'c->run' and in the functions it is given if it changes none
  return c->run(head->next); // expected-error {{'head->next' is reached through a pointer to const, and 'c->run' may change}}
}
int promised_looks(const struct entry *head, const struct command *c) {
  return head->next ? c->look(head->next) : 0;
}
