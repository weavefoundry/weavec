// RFC 0048 (amendment 22): an address in an object's own bytes that a struct
// holds, from a function whose body is not seen, from another object, or stored
// by a lambda through what it captured.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
#include <array>
#include <vector>
#include <weavec.h>
struct Number { const int *at = nullptr; };
struct Grid {
  std::array<int, 4> cells{};
  std::vector<int> heap;
  int one = 0;
  Number number;
  const int *plain = nullptr;
  int &cell(int i);          // defined elsewhere
  const int *first() const;
  std::vector<Number> all;
  void a() { number = Number{&cell(1)}; } // expected-error {{'this' is kept by 'this->number', and 'a' only borrows it [weavec-safe:escape]}}
  void b() { number = Number{first()}; } // expected-error {{'this' is kept by 'this->number', and 'b' only borrows it [weavec-safe:escape]}}
  void c() { all.push_back(Number{&cell(1)}); } // expected-error {{'this' is kept by 'this->all', and 'c' only borrows it [weavec-safe:escape]}}
  void d() { plain = &cell(1); } // expected-error {{'this' is kept by 'plain', and 'd' only borrows it [weavec-safe:escape]}}
  void e(std::vector<Number> &out) { out.push_back(Number{&cell(2)}); } // expected-error {{'this' is kept by 'out', and 'e' only borrows it [weavec-safe:escape]}}
  void f() { Number n; n.at = &cell(0); number = n; } // expected-error {{'this' is kept by 'this->number', and 'f' only borrows it [weavec-safe:escape]}}
  int g() { Number n{&cell(0)}; return *n.at; }
};
struct Other { std::vector<int> heap; int size = 0; std::vector<double> d; int &at(int); double &real(int); Number n;
  void a() { n = Number{&at(1)}; } // expected-error {{'this' is kept by 'this->n', and 'a' only borrows it [weavec-safe:escape]}}
};
struct Heap { std::vector<int> heap; int &at(int); Number n; const int *p = nullptr;
  void a() { n = Number{&at(1)}; }
  void b() { p = &at(1); }
};
int &pick(Grid &g);
void keep(Grid &g, std::vector<Number> &out) { out.push_back(Number{&pick(g)}); } // expected-error {{the address of 'g' is kept by 'out', and 'keep' only borrows it [weavec-safe:escape]}}
void keepHeap(Heap &h, std::vector<Number> &out) { out.push_back(Number{&h.at(0)}); }
