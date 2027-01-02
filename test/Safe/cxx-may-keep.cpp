// RFC 0053 amendment 116: the note about a function of another file that may
// keep an aliased object says what to write if it keeps nothing.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
class WEAVEC_ALIASED History {
public:
  void open();
  void look() const WEAVEC_BORROWED;
  void keep() WEAVEC_ESCAPES;
  int n = 0;
};
void read(const History &from);
void lent(const History &WEAVEC_BORROWED from);
class Editor {
public:
  void a() { history_.open(); } // expected-error {{'this' is kept by 'open', and 'a' only borrows it [weavec-safe:escape]}} expected-note {{if 'open' keeps no address of its object, write WEAVEC_BORROWED after its parameter list instead}}
  void b() { history_.look(); }
  void c() { history_.keep(); } // expected-error {{'this' is kept by 'keep', and 'c' only borrows it [weavec-safe:escape]}}
  void d() { read(history_); } // expected-error {{'this' is kept by 'read', and 'd' only borrows it [weavec-safe:escape]}} expected-note {{if 'read' keeps no address of what 'from' refers to, write WEAVEC_BORROWED after that parameter's '&' instead}}
  void e() { lent(history_); }

private:
  History history_;
};
void f(History &of) {
  read(of);
}
