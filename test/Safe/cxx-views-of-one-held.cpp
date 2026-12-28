// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 166: two objects that each refer to one may be given together:
// the function they are given to reads what the one leads to as what the other's
// may be, however its member holds the view.
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>
struct Name { std::string text; };
void sink(std::string_view v);
struct Read { std::vector<std::span<const Name>> chunks; };
struct R1 { std::span<const Name> c; };
struct W1 { std::span<Name> c; };
struct WO { std::optional<std::span<Name>> c; };
struct WM { std::map<int, std::span<Name>> c; };
struct WA { std::array<std::span<Name>, 2> c; };
struct WF { std::reference_wrapper<Name> c; };
struct WVF { std::vector<std::reference_wrapper<Name>> c; };
struct WU { std::unique_ptr<std::span<Name>> c; };
struct WT { std::tuple<std::span<Name>, int> c; };
struct WW { std::vector<W1> c; };
struct WN { WW w; };
struct WP1 { Name *c; };
struct WP { std::vector<Name *> c; };
struct WR { Name &c; };
void b1(const Read &r, const W1 &w) { std::string_view v = r.chunks[0][0].text; w.c[0].text = "x"; sink(v); } // expected-error {{'v' points into 'r.chunks', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
void b2(const Read &r, const WO &w) { std::string_view v = r.chunks[0][0].text; (*w.c)[0].text = "x"; sink(v); } // expected-error {{'v' points into 'r.chunks', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
void b3(const Read &r, const WM &w) { std::string_view v = r.chunks[0][0].text; w.c.at(1)[0].text = "x"; sink(v); } // expected-error {{'v' points into 'r.chunks', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
void b4(const Read &r, const WA &w) { std::string_view v = r.chunks[0][0].text; w.c[1][0].text = "x"; sink(v); } // expected-error {{'v' points into 'r.chunks', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
void b5(const Read &r, const WF &w) { std::string_view v = r.chunks[0][0].text; w.c.get().text = "x"; sink(v); } // expected-error {{'v' points into 'r.chunks', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
void b6(const Read &r, const WVF &w) { std::string_view v = r.chunks[0][0].text; w.c[0].get().text = "x"; sink(v); } // expected-error {{'v' points into 'r.chunks', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
void b7(const Read &r, const WU &w) { std::string_view v = r.chunks[0][0].text; (*w.c)[0].text = "x"; sink(v); } // expected-error {{'w.c' is 'const' here, and what it points to is written [weavec-safe:owner-path]}} // expected-error {{'v' points into 'r.chunks', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
void b8(const Read &r, const WT &w) { std::string_view v = r.chunks[0][0].text; std::get<0>(w.c)[0].text = "x"; sink(v); } // expected-error {{'v' points into 'r.chunks', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
void b9(const Read &r, const WN &w) { std::string_view v = r.chunks[0][0].text; w.w.c[0].c[0].text = "x"; sink(v); } // expected-error {{'v' points into 'r.chunks', which the call to 'operator=' may change through 'w.w' [weavec-safe:stale-borrow]}}
void b10(const Read &r, const WP1 &w) { std::string_view v = r.chunks[0][0].text; w.c->text = "x"; sink(v); } // expected-error {{'w.c->text' is reached through a pointer kept in memory, and 'operator=' may change what it owns [weavec-safe:owner-path]}}
void b11(const Read &r, const WP &w) { std::string_view v = r.chunks[0][0].text; w.c[0]->text = "x"; sink(v); } // expected-error {{'w.c[0]->text' is reached through a pointer kept in memory, and 'operator=' may change what it owns [weavec-safe:owner-path]}}
void b12(const Read &r, const WR &w) { std::string_view v = r.chunks[0][0].text; w.c.text = "x"; sink(v); } // expected-error {{'v' points into 'r.chunks', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
void b13(const R1 &r, const WR &w) { std::string_view v = r.c[0].text; w.c.text = "x"; sink(v); } // expected-error {{'v' points into 'r.c', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
void b14(const WR &w, const WN &r) { std::string_view v = r.w.c[0].c[0].text; w.c.text = "x"; sink(v); } // expected-error {{'v' points into 'r.w', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
void b15(const WR &w, const WU &r) { std::string_view v = (*r.c)[0].text; w.c.text = "x"; sink(v); } // expected-error {{'v' points into 'r.c', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
void b16(const W1 &w, const R1 &r) { for (const Name &n : r.c) { w.c[0].text = "x"; sink(n.text); } }
void b17(const W1 &w, const R1 &r) { for (const Name &n : r.c) { std::string_view v = n.text; w.c[0].text = "x"; sink(v); } } // expected-error {{'v' points into 'r.c', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
void b18(W1 w, R1 r) { std::string_view v = r.c[0].text; w.c[0].text = "x"; sink(v); } // expected-error {{'v' points into 'r.c', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
void b19(W1 w, Read r) { std::string_view v = r.chunks[0][0].text; w.c[0].text = "x"; sink(v); } // expected-error {{'v' points into 'r.chunks', which the call to 'operator=' may change through 'w.c' [weavec-safe:stale-borrow]}}
