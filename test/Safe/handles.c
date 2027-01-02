// RFC 0054 amendment 34: a pointer to a struct that holds pointers becomes a
// plain `void *` wherever one is declared, not only as an argument.
// RUN: %weavec_cc -fweavec-safe -fsyntax-only -Xclang -verify %s
#include <stddef.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
};
struct list {
  struct node *WEAVEC_OWNED head;
};
void visit(void *context);

void *iterator(const struct list *l WEAVEC_LIFETIMEBOUND) { return l->head; }
void *either(struct list *l WEAVEC_LIFETIMEBOUND, int first) {
  return first ? l->head : NULL;
}
void by_local(struct node *n) {
  void *it = n;
  visit(it);
  it = n->next;
  visit(it);
}

struct text {
  const char *WEAVEC_BORROWED at;
};
struct stream {
  int (*get)(void *);
  void *WEAVEC_BORROWED data;
};
int run(struct stream *s);
int text_get(void *data) {
  struct text *t = data;
  return *t->at != 0;
}
int by_member(const char *text) {
  struct text t = {text};
  struct stream s;
  s.get = text_get;
  s.data = &t;
  return run(&s);
}
int by_initializer(const char *text) {
  struct text t = {text};
  struct stream s = {text_get, &t};
  return run(&s);
}

// One that states its size is bytes.
void *WEAVEC_SIZED_BY(8) bytes(struct node *n WEAVEC_LIFETIMEBOUND) {
  return n; // expected-error {{writing 'struct node' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}} expected-note {{copy it as its own type}} expected-note {{explains this rule}}
}
void by_bytes(struct node *n) {
  void *WEAVEC_SIZED_BY(8) at = n; // expected-error {{writing 'struct node' as bytes could forge}} expected-note {{copy it as its own type}}
  memset(at, 1, 8);
  char *text = (char *)n; // expected-error {{writing 'struct node' as bytes could forge}} expected-note {{copy it as its own type}}
  text[0] = 1;
}
