// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 245: two callables that are used together: one returns a
// view of what the other changes.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>

namespace n1 {
using SV = std::string_view;
struct Row { std::string name; };
struct Cur { std::function<bool()> next; std::function<const Row &()> row; std::function<SV()> text; };
size_t a1(const Cur &c) { size_t n = 0; while (c.next()) n += c.row().name.size() + c.text().size(); return n; }
size_t a2(const Cur &c) { const Row &r = c.row(); c.next(); return r.name.size(); } // expected-error {{'r' was taken from 'c.row' before the call of 'c.next', which may change what 'c.next' holds, 'c.row' [weavec-safe:stale-borrow]}}
size_t a3(const Cur &c) { SV r = c.text(); c.next(); return r.size(); } // expected-error {{'r' was taken from 'c.text' before the call of 'c.next', which may change what 'c.next' holds, 'c.text' [weavec-safe:stale-borrow]}}
size_t a4(const Cur &c) { size_t n = 0; while (c.next()) { const Row &r = c.row(); SV t = c.text(); n += r.name.size() + t.size(); } return n; }
size_t a5(const std::function<bool()> &next, const std::function<const Row &()> &row) { size_t n = 0; while (next()) { const Row &r = row(); n += r.name.size(); } return n; }
size_t a6(const std::function<bool()> &next, const std::function<const Row &()> &row) { const Row &r = row(); next(); return r.name.size(); } // expected-error {{'r' was taken from 'row' before the call of 'next', which may change what 'next' holds, 'row' [weavec-safe:stale-borrow]}}
size_t a7(const std::function<bool()> &next, const std::function<SV()> &text) { SV r = text(); next(); return r.size(); } // expected-error {{'r' was taken from 'text' before the call of 'next', which may change what 'next' holds, 'text' [weavec-safe:stale-borrow]}}
size_t a8(std::function<bool()> next, std::function<SV()> text) { SV r = text(); next(); return r.size(); } // expected-error {{'r' was taken from 'text' before the call of 'next', which may change what 'next' holds, 'text' [weavec-safe:stale-borrow]}}
struct Obj { std::function<bool()> next; std::function<SV()> text; size_t run() const { size_t n = 0; while (next()) { SV t = text(); n += t.size(); } return n; } size_t bad() const { SV t = text(); next(); return t.size(); } }; // expected-error {{'t' was taken from 'text' before the call of 'this->next', which may change what 'this->next' holds, 'text' [weavec-safe:stale-borrow]}}
size_t b1() { std::vector<Row> rows{{"a"}, {"b"}}; size_t at = 0; Row now; return a1({[&] { if (at == rows.size()) return false; now = rows[at++]; return true; }, [&]() -> const Row & { return now; }, [&]() -> SV { return now.name; }}); }
size_t b2() { std::vector<Row> rows{{"a"}, {"b"}}; std::vector<Row> cache; return a1({[] { return false; }, [&]() -> const Row & { return cache[0]; }, [&]() -> SV { cache.push_back(rows[0]); return cache.back().name; }}); } // expected-error {{one lambda that 'a1' calls returns a view of 'cache', which another changes [weavec-safe:call-alias]}}
void c1(const std::function<SV()> &text, const std::function<void(SV)> &out) { SV t = text(); out(t); out(t); out(text()); }
void c2() { std::string s = "a", log; c1([&]() -> SV { return s; }, [&](SV t) { log += t; }); }
void c3() { std::string s = "a"; c1([&]() -> SV { return s; }, [&](SV t) { s += t; }); } // expected-error {{one lambda that 'c1' calls returns a view of 's', which another changes [weavec-safe:call-alias]}}
void c4() { std::string s = "a"; Cur c{[&] { s += "x"; return true; }, nullptr, [&]() -> SV { return s; }}; a3(c); }
template <class N, class T> size_t d1(N next, T text) { SV r = text(); next(); return r.size(); } // expected-error {{'r' points into 'text', which the call to the lambda may change through 'next' [weavec-safe:stale-borrow]}}
size_t d2() { std::string s = "a"; return d1([&] { s += "x"; }, [&]() -> SV { return s; }); } 
size_t d3() { std::string s = "a"; int n = 0; return d1([&] { ++n; }, [&]() -> SV { return s; }); }
size_t d4() { std::string s = "a"; std::function<SV()> text = [&]() -> SV { return s; }; std::function<void()> next = [&] { s += "x"; }; SV t = text(); next(); return t.size(); } // expected-error {{'t' was taken from 's' before the call of 'next', which changes 's' [weavec-safe:stale-borrow]}}
size_t d5() { std::string s = "a", o; std::function<SV()> text = [&]() -> SV { return s; }; std::function<void()> next = [&] { o += "x"; }; SV t = text(); next(); return t.size(); }
size_t d6(const std::function<SV()> &text) { std::string o; auto next = [&] { o += "x"; }; SV t = text(); next(); return t.size(); }
size_t d7(const std::function<SV()> &text, const std::function<bool(int)> &keep) { size_t n = 0; for (int i = 0; i < 3; ++i) { if (!keep(i)) continue; SV t = text(); n += t.size(); } return n; }
} // namespace n1
namespace n2 {
using SV = std::string_view;
struct Field { std::string name; std::function<SV(const std::string &)> get; std::function<void(std::string &, SV)> set; };
size_t dump(const std::vector<Field> &fs, const std::string &row, std::string &out) { for (const auto &f : fs) { SV v = f.get(row); out += f.name; out += v; } return out.size(); }
void copy(const std::vector<Field> &fs, const std::string &from, std::string &to) { for (const auto &f : fs) f.set(to, f.get(from)); }
size_t use() { std::vector<Field> fs{{"a", [](const std::string &s) -> SV { return SV(s).substr(0, 1); }, [](std::string &d, SV v) { d += v; }}, {"b", [](const std::string &s) -> SV { return s; }, [](std::string &d, SV v) { d.assign(v); }}}; std::string r = "x", o; copy(fs, r, o); return dump(fs, r, o); }
struct Theme { std::map<std::string, std::string, std::less<>> colors; };
struct Ui { std::function<SV(SV)> color; std::function<void(SV)> print; void line(SV a) const { print(color(a)); SV c = color(a); print(c); print(a); } };
void ui() { Theme t; std::string log; Ui u{[&t](SV n) -> SV { auto it = t.colors.find(n); return it == t.colors.end() ? SV("none") : SV(it->second); }, [&log](SV s) { log += s; log += '\n'; }}; u.line("red"); }
void ui2() { Theme t; Ui u{[&t](SV n) -> SV { auto it = t.colors.find(n); return it == t.colors.end() ? SV("none") : SV(it->second); }, [&t](SV s) { t.colors["last"] = std::string(s); }}; u.line("red"); } // expected-error {{one lambda that 'line' calls returns a view of 't.colors', which another changes [weavec-safe:call-alias]}}
class Lex { std::string text_; size_t at_ = 0; public: explicit Lex(std::string t) : text_(std::move(t)) {} SV next() { SV r = SV(text_).substr(at_, 1); ++at_; return r; } bool more() const { return at_ < text_.size(); } };
size_t each(const std::function<bool()> &more, const std::function<SV()> &next, const std::function<void(SV)> &f) { size_t n = 0; while (more()) { f(next()); ++n; } return n; }
size_t lexed() { Lex l("abc"); std::string out; return each([&] { return l.more(); }, [&] { return l.next(); }, [&](SV s) { out += s; }); }
struct Store { std::map<int, std::string> m; const std::string *find(int k) const { auto it = m.find(k); return it == m.end() ? nullptr : &it->second; } };
struct Api { std::function<const std::string *(int)> load; std::function<void(int, const std::string &)> save; std::function<void(SV)> log; void run() const { const std::string *a = load(1); if (a != nullptr) { log(*a); save(2, *a); } } };
void api() { Store s; std::string log; Api a{[&s](int k) { return s.find(k); }, [&s](int k, const std::string &v) { s.m[k] = v; }, [&log](SV t) { log += t; }}; a.run(); } 
void api2() { Store s, d; std::string log; Api a{[&s](int k) { return s.find(k); }, [&d](int k, const std::string &v) { d.m[k] = v; }, [&log](SV t) { log += t; }}; a.run(); }
struct Hooks { std::function<SV()> title; std::function<void()> redraw; void show() const { std::string t(title()); redraw(); if (!t.empty()) redraw(); } void show2() const { SV t = title(); redraw(); if (!t.empty()) redraw(); } }; // expected-error {{'t' was taken from 'title' before the call of 'this->redraw', which may change what 'this->redraw' holds, 'title' [weavec-safe:stale-borrow]}}
} // namespace n2
