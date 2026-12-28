// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 amendment 7: the names of a structured binding are parts of one
// object, and one is moved out of without the others.
#include <string>
#include <utility>
#include <vector>
#include <map>
#include <tuple>
struct P { std::string a, b; };
std::vector<std::pair<std::string, std::string>> all();
std::vector<P> alls();
void sink(std::string);
void f1() { for (auto &p : all()) { sink(std::move(p.first)); sink(std::move(p.second)); } }
void f2() { for (auto &[a, b] : all()) { sink(std::move(a)); sink(std::move(b)); } }
void f3() { for (auto &[a, b] : alls()) { sink(std::move(a)); sink(std::move(b)); } }
void f4() { for (auto [a, b] : all()) { sink(std::move(a)); sink(std::move(b)); } }
void f5() { for (auto &[a, b] : all()) { sink(std::move(a)); sink(a); } } // expected-error {{'a' is used after it was moved [weavec-safe:owner-moved]}}
void f6() { for (auto &[a, b] : alls()) { sink(std::move(b)); sink(b); } } // expected-error {{'b' is used after it was moved [weavec-safe:owner-moved]}}
void f7() { auto [a, b] = P{"x", "y"}; sink(std::move(a)); sink(b); a = "z"; sink(a); }
void f8() { auto [a, b] = std::tuple<std::string, std::string>("x", "y"); sink(std::move(a)); sink(b); sink(std::move(b)); }
void f9() { auto [a, b] = std::tuple<std::string, std::string>("x", "y"); sink(std::move(a)); sink(b); a = "q"; sink(a); }
void g3(std::pair<std::string, int> &p) { auto &[a, b] = p; sink(std::move(a)); a = "k"; }
void g4(std::map<std::string, std::string> &m) { for (auto &[k, v] : m) sink(std::exchange(v, {})); }
void g5() { auto [a, b] = P{"x", "y"}; const char &c = a[0]; sink(std::move(a)); sink(std::string(1, c)); } // expected-error {{'c' points into 'a', which was moved [weavec-safe:stale-borrow]}}
void g6() { auto [a, b] = std::pair<std::string, std::string>("x", "y"); const char &c = a[0]; sink(std::move(a)); sink(std::string(1, c)); } // expected-error {{'c' points into 'this object', which was moved [weavec-safe:stale-borrow]}}
void g7() { auto [a, b] = P{"x", "y"}; for (int i = 0; i < 2; ++i) sink(std::move(a)); } // expected-error {{'a' is used after it was moved [weavec-safe:owner-moved]}}
