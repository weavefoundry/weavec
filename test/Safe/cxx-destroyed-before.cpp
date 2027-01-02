// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 §2: the locals of a scope end in the reverse of their order, so one
// that is declared after what refers to it is gone when that is destroyed.
#include <optional>
#include <string>
#include <vector>
#include <weavec/task.h>
using weavec::task;
task<void> incr(int &n);
task<void> incs(std::string &n);
struct Loud { int &r; ~Loud(); };
struct Loud2 { std::string &r; ~Loud2(); };
void a1() { std::vector<task<void>> t; int n = 0; t.push_back(incr(n)); } // expected-error {{'n' is destroyed before 't', whose destructor may use it [weavec-safe:stale-borrow]}}
void a2() { std::vector<task<void>> t; std::string n; t.push_back(incs(n)); } // expected-error {{'n' is destroyed before 't', whose destructor may use it [weavec-safe:stale-borrow]}}
void a3() { std::vector<Loud> t; int n = 0; t.push_back(Loud{n}); } // expected-error {{'n' is destroyed before 't', whose destructor may use it [weavec-safe:stale-borrow]}}
void a4() { std::vector<Loud2> t; std::string n; t.push_back(Loud2{n}); } // expected-error {{'n' is destroyed before 't', whose destructor may use it [weavec-safe:stale-borrow]}}
void a5() { std::optional<Loud> t; int n = 0; t.emplace(Loud{n}); } // expected-error {{'n' is destroyed before 't', whose destructor may use it [weavec-safe:stale-borrow]}}
void a6() { std::string n; std::vector<Loud2> t; t.push_back(Loud2{n}); }
void a7() { std::optional<task<void>> t; { int n = 0; t.emplace(incr(n)); } } // expected-error {{'t' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
