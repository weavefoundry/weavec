// RFC 0063 amendment 5: an annotation after a function's parameters, or on a
// number, says nothing, and is an error where it was silent.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cxx -std=c++20 -x c++ -DCXX -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify=cxx -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

struct node {
  int value;
};

int made(struct node **out) WEAVEC_OWNED_IF(return == 0); // expected-error {{WEAVEC_OWNED_IF is after the parameters of 'made', where it says nothing [weavec-safe:bad-annotation]}} cxx-error {{WEAVEC_OWNED_IF is after the parameters of 'made', where it says nothing [weavec-safe:bad-annotation]}}
struct node *create(void) WEAVEC_OWNED; // expected-error {{WEAVEC_OWNED is after the parameters of 'create', where it says nothing [weavec-safe:bad-annotation]}} cxx-error {{WEAVEC_OWNED is after the parameters of 'create', where it says nothing [weavec-safe:bad-annotation]}}
int keep(struct node *p) WEAVEC_ESCAPES; // expected-error {{WEAVEC_ESCAPES is after the parameters of 'keep', where it says nothing [weavec-safe:bad-annotation]}} cxx-error {{WEAVEC_ESCAPES is after the parameters of 'keep', where it says nothing [weavec-safe:bad-annotation]}}
struct node *WEAVEC_OWNED right(void);
int kept(struct node *WEAVEC_ESCAPES p);

#ifdef CXX
// In C++ it says that a member function keeps its object.
struct list {
  void add(node &n) WEAVEC_ESCAPES;
  static void drop(node &n) WEAVEC_ESCAPES; // cxx-error {{WEAVEC_ESCAPES is after the parameters of 'drop', where it says nothing [weavec-safe:bad-annotation]}}
};
void use(list &WEAVEC_ESCAPES all, node &n) {
  made(nullptr);
  create();
  keep(&n);
  all.add(n);
  list::drop(n);
}
#else
int WEAVEC_OWNED count(void); // expected-error {{WEAVEC_OWNED is on a number, and is for a pointer [weavec-safe:bad-annotation]}}
int number(int WEAVEC_ESCAPES n); // expected-error {{WEAVEC_ESCAPES is on a number, and is for a pointer [weavec-safe:bad-annotation]}}

int use(struct node *n) {
  return made(0) + keep(n) + count() + number(1) + (create() != 0);
}
#endif
