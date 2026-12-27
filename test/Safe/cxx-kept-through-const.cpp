// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0052 amendment 27: an object that a function is given as `const` keeps a
// borrow only in a `mutable` member that has a place for one.
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <optional>
struct Document { std::unordered_map<std::string_view, int> labels; };
struct Counted { mutable int n = 0; std::string_view text; };
struct Cached { mutable std::string_view last; };
struct Inner { std::vector<std::optional<Cached>> all; };
void put(const Document &d, std::string_view v);
void put(const Counted &d, std::string_view v);
void put(const Cached &d, std::string_view v);
void put(const Inner &d, std::string_view v);
void a(const Document &d) { std::string s = "a"; put(d, s); }
void b(const Counted &d) { std::string s = "a"; put(d, s); }
void c(const Cached &d) { std::string s = "a"; put(d, s); } // expected-error {{a borrow of 's' is stored in 'd', which outlives it [weavec-safe:escape]}}
void d(const Inner &d) { std::string s = "a"; put(d, s); } // expected-error {{a borrow of 's' is stored in 'd', which outlives it [weavec-safe:escape]}}
std::size_t e() { Cached d; { std::string s = "a"; put(d, s); } return d.last.size(); } // expected-error {{'d' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
