// RFC 0064, amendment 14: a borrow of a counted block that is passed on, from
// a struct with a member of type char.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
/* Passing a borrowed pointer to a counted struct on is refused when the struct
   that holds the borrow has a member of type 'char': "'p' is borrowed for this
   call and cannot be passed to the escaping parameter ''". With 'short a' it is
   accepted, and with 'int refs' not counted too. Nothing says WEAVEC_ESCAPES.
   The "certain" fix, 'struct parser *WEAVEC_ESCAPES p', is wrong. */
#include <weavec.h>
struct file {
  int WEAVEC_REFCOUNT refs;
  int line;
};
struct parser {
  struct file *WEAVEC_BORROWED f;
  char a;
};
int file_line(struct file *);
int line_of(struct parser *p) { return file_line(p->f); }
