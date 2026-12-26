// RFC 0056 amendment 56: a struct with a pointer whose last member may run on
// past it (`T data[]`, `T data[1]`) is not indexed or stepped: what follows it
// may be that member's bytes, and they would be read as pointers.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify %s
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stddef.h>
#include <weavec.h>

struct text {
  int *next;
  char bytes[];
};
struct old {
  int *next;
  char bytes[1];
};
struct outer {
  int n;
  struct old last;
};
struct plain {
  size_t length;
  char bytes[];
};
struct fixed {
  int *next;
  char bytes[2];
};

int *at(struct text *p, int i) { return p[i].next; } // expected-error {{'p' is indexed or offset, and what follows 'struct text' may be more of its last member 'bytes', whose bytes would be read as pointers [weavec-safe:index-single]}} expected-note {{keep the structs apart: an array of pointers to them, each in its own block}} expected-note {{'weavec explain index-single' explains this rule}}
int *second(struct old *p) { return p[1].next; } // expected-error {{'p' is indexed or offset}} expected-note {{if 'bytes' has one element, declare it without the array}}
int *step(struct text *p) { return (p + 1)->next; } // expected-error {{'p' is indexed or offset}} expected-note {{keep}}
int *up(struct text *p) { // expected-error@+1 {{'p' is indexed or offset}} expected-note@+1 {{keep}}
  p++;
  return p->next;
}
int *nested(struct outer *p) { return p[1].last.next; } // expected-error {{'p' is indexed or offset}} expected-note {{if}}
int *local(void) {
  struct old all[4] = {{0}};
  return all[2].next; // expected-error {{'all' is indexed or offset}} expected-note {{if}}
}

int *first(struct text *p) { return p[0].next; }
char inside(struct text *p, int i) { return p->bytes[i]; }
size_t next(struct plain *p) { return p[1].length; }
int *of(struct fixed *p, int i) { return p[i].next; }
int *each(struct text **p, int i) { return p[i]->next; }
