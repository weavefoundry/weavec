// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 244: a view that a callable returns is of what it was given,
// if its type may say so, and stays good after the next call.
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>
#include <weavec.h>

namespace n1 {
// parser combinators
struct Input { std::string_view text; size_t at = 0; };
template <class T> struct Parsed { T value; Input rest; };
template <class T> using Parser = std::function<std::optional<Parsed<T>>(Input)>;
Parser<char> ch(char c) { return [c](Input in) -> std::optional<Parsed<char>> { if (in.at < in.text.size() && in.text[in.at] == c) return Parsed<char>{c, {in.text, in.at + 1}}; return std::nullopt; }; }
template <class T> Parser<std::vector<T>> many(Parser<T> p) { return [p = std::move(p)](Input in) -> std::optional<Parsed<std::vector<T>>> { std::vector<T> out; while (auto r = p(in)) { out.push_back(std::move(r->value)); in = r->rest; } return Parsed<std::vector<T>>{std::move(out), in}; }; }
template <class A, class B> Parser<std::pair<A, B>> seq(Parser<A> a, Parser<B> b) { return [a = std::move(a), b = std::move(b)](Input in) -> std::optional<Parsed<std::pair<A, B>>> { auto x = a(in); if (!x) return std::nullopt; auto y = b(x->rest); if (!y) return std::nullopt; return Parsed<std::pair<A, B>>{{std::move(x->value), std::move(y->value)}, y->rest}; }; }
template <class T> Parser<T> alt(std::vector<Parser<T>> all) { return [all = std::move(all)](Input in) -> std::optional<Parsed<T>> { for (const auto &p : all) if (auto r = p(in)) return r; return std::nullopt; }; }
template <class T, class F> auto map(Parser<T> p, F f) -> Parser<decltype(f(std::declval<T>()))> { using U = decltype(f(std::declval<T>())); return [p = std::move(p), f = std::move(f)](Input in) -> std::optional<Parsed<U>> { auto r = p(in); if (!r) return std::nullopt; return Parsed<U>{f(std::move(r->value)), r->rest}; }; }
size_t parse(std::string_view s) {
  int seen = 0;
  auto digits = many(alt<char>({ch('1'), ch('2'), map(ch('3'), [&seen](char c) { ++seen; return c; })}));
  auto num = map(digits, [](std::vector<char> v) { return v.size(); });
  auto pair = seq(num, many(ch(' ')));
  auto r = pair(Input{s, 0});
  return r ? r->value.first + (size_t)seen : 0;
}
Parser<char> badparse() { int seen = 0; return map(ch('3'), [&seen](char c) { ++seen; return c; }); } // expected-error {{what is returned points into 'seen', which does not outlive the function [weavec-safe:escape]}}
// signals with connection objects
class Signal {
public:
  using Slot = std::function<void(int)>;
  int connect(Slot s) { slots_.emplace(next_, std::move(s)); return next_++; }
  void disconnect(int id) { slots_.erase(id); }
  void emit(int v) const { for (const auto &[id, s] : slots_) s(v); }
private:
  std::map<int, Slot> slots_; int next_ = 0;
};
class Counter { public: explicit Counter(Signal &s) : id_(s.connect([](int) {})) {} int total() const { return n_; } private: int n_ = 0; int id_; };
int sig() { Signal s; int sum = 0; std::vector<int> got; int a = s.connect([&sum](int v) { sum += v; }); s.connect([&got](int v) { got.push_back(v); }); s.emit(1); s.disconnect(a); s.emit(2); return sum + (int)got.size(); } // one
int sig2() { int sum = 0; std::vector<int> got; Signal s; int a = s.connect([&sum](int v) { sum += v; }); s.connect([&got](int v) { got.push_back(v); }); s.emit(1); s.disconnect(a); s.emit(2); return sum + (int)got.size(); }
// lazily computed values
template <class T> class Lazy { public: explicit Lazy(std::function<T()> f) : f_(std::move(f)) {} const T &get() { if (!v_) { v_ = f_(); f_ = nullptr; } return *v_; } private: std::function<T()> f_; std::optional<T> v_; };
size_t lazy(const std::string &name) { Lazy<std::string> l([&name] { return name + "!"; }); return l.get().size() + l.get().size(); }
template <class F> auto lazily(F f) { return Lazy<decltype(f())>(std::move(f)); }
size_t lazy2(const std::string &name) { auto l = lazily([&name] { return name + "!"; }); return l.get().size() + l.get().size(); }
Lazy<std::string> lazy3() { std::string name = "a"; return lazily([&name] { return name + "!"; }); } // expected-error {{'lazily([&name] { return name + "!"; })' holds a borrow of 'name' and is returned [weavec-safe:escape]}}
Lazy<std::string> lazy4(const std::string &name WEAVEC_LIFETIMEBOUND) { return Lazy<std::string>([&name] { return name + "!"; }); }
size_t lazy5() { std::string n = "abc"; auto l = lazy4(n); return l.get().size(); }
size_t lazy6() { Lazy<std::string> l([] { return std::string(); }); { std::string n = "abc"; l = lazy4(n); } return l.get().size(); } // expected-error {{'l' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
// retry / memoize / compose
template <class F> auto memo(F f) { return [f = std::move(f), seen = std::unordered_map<int, int>()](int n) mutable { auto it = seen.find(n); if (it != seen.end()) return it->second; int v = f(n); seen.emplace(n, v); return v; }; }
int memos() { int calls = 0; auto sq = memo([&calls](int n) { ++calls; return n * n; }); return sq(3) + sq(3) + calls; }
std::function<int(int)> badmemo() { int calls = 0; return memo([&calls](int n) { ++calls; return n * n; }); } // expected-error {{what is returned points into 'calls', which does not outlive the function [weavec-safe:escape]}}
template <class F, class G> auto compose(F f, G g) { return [f = std::move(f), g = std::move(g)](auto x) { return g(f(x)); }; }
int comp() { int k = 2; auto h = compose([&k](int x) { return x * k; }, [](int x) { return x + 1; }); return h(3); }
auto badcomp() { int k = 2; return compose([&k](int x) { return x * k; }, [](int x) { return x + 1; }); } // expected-error {{what is returned points into 'k', which does not outlive the function [weavec-safe:escape]}}
template <class F> auto retry(int n, F f) -> decltype(f()) { for (int i = 0; i < n; ++i) if (auto r = f()) return r; return f(); }
std::optional<int> tries() { int n = 0; return retry(3, [&n]() -> std::optional<int> { return ++n > 2 ? std::optional<int>(n) : std::nullopt; }); }
} // namespace n1
namespace n2 {
using SV = std::string_view;
using Cut = std::function<SV(SV)>;
using Pull = std::function<SV()>;
SV twice(const Cut &c WEAVEC_LIFETIMEBOUND, SV in) { SV a = c(in); SV b = c(a); return b.size() > 1 ? a : b; }
SV loop(const std::vector<Cut> &all WEAVEC_LIFETIMEBOUND, SV in) { for (const auto &c : all) in = c(in); return in; }
size_t use() { Cut trim = [](SV s) { while (!s.empty() && s[0] == ' ') s.remove_prefix(1); return s; }; std::string t = "  a"; return twice(trim, t).size() + loop({trim, trim}, t).size(); }
size_t bad1() { std::string buf; Cut c = [&buf](SV s) -> SV { buf += s; return buf; }; std::string t = "aa"; return twice(c, t).size(); } // expected-error {{what the lambda returns refers to 'buf', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
size_t bad2() { Cut c = [buf = std::string()](SV s) mutable -> SV { buf += s; return buf; }; std::string t = "aa"; return twice(c, t).size(); } // expected-error {{what the lambda returns refers to 'buf', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
size_t bad3() { std::string buf; std::string t = "aa"; return twice([&buf](SV s) -> SV { buf += s; return buf; }, t).size(); } // expected-error {{what the lambda returns refers to 'buf', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
size_t bad4() { std::string t = "aa"; return twice([buf = std::string()](SV s) mutable -> SV { buf += s; return buf; }, t).size(); } // expected-error {{what the lambda returns refers to 'buf', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
size_t ok1() { std::map<std::string, std::string, std::less<>> names{{"a", "b"}}; Cut c = [&names](SV s) -> SV { auto it = names.find(s); return it == names.end() ? s : SV(it->second); }; std::string t = "aa"; return twice(c, t).size(); }
SV bad5() { std::map<std::string, std::string, std::less<>> names{{"a", "b"}}; Cut c = [&names](SV s) -> SV { auto it = names.find(s); return it == names.end() ? s : SV(it->second); }; return c("aa"); } // expected-error {{what is returned points into 'names', which does not outlive the function [weavec-safe:escape]}}
size_t pull() { std::vector<std::string> lines{"a", "b"}; size_t at = 0; std::string line; Pull next = [&]() -> SV { line = at < lines.size() ? lines[at++] : ""; return line; }; size_t n = 0; for (SV s = next(); !s.empty(); s = next()) n += s.size(); return n; }
size_t bad6(const Pull &p) { SV a = p(); SV b = p(); return a.size() + b.size(); } // expected-error {{'a' was taken from 'p' before the call of 'p', which may change what 'p' holds, 'p' [weavec-safe:stale-borrow]}}
struct Lexer { std::vector<Cut> rules; Cut last; SV run(SV in) const { for (const auto &r : rules) in = r(in); return last ? last(in) : in; } void add(Cut c) { rules.push_back(std::move(c)); } };
size_t lex() { Lexer l; l.add([](SV s) { return s.substr(1); }); std::string t = "abc"; SV r = l.run(t); SV q = l.run(r); return r.size() + q.size(); }
size_t bad7() { Lexer l; std::string buf; l.add([&buf](SV s) -> SV { buf = std::string(s) + "x"; return buf; }); std::string t = "abc"; SV r = l.run(t); SV q = l.run(r); return r.size() + q.size(); } // expected-error {{what the lambda returns refers to 'buf', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}} // expected-error {{a callable in 'l' may change 'buf', which is passed with it [weavec-safe:call-alias]}} // expected-error {{'r' was taken from 'buf' before the call to 'run', which may call the lambda, which changes 'buf' [weavec-safe:stale-borrow]}}
SV ptr(SV (*f)(SV), SV in) { SV a = f(in); SV b = f(in); return a.empty() ? b : a; }
struct Node { int v = 0; std::vector<Node> kids; };
using Next = std::function<const Node *(const Node &)>;
int walk(const Next &next, const Node &n) { int s = 0; const Node *prev = &n; for (const Node *p = &n; p; p = next(*p)) { s += p->v - prev->v; prev = p; } return s; }
int w1() { Node n; n.kids.push_back({}); return walk([](const Node &x) { return x.kids.empty() ? nullptr : &x.kids[0]; }, n); }
int bad8() { std::vector<Node> made(1); Node n; return walk([&made](const Node &) -> const Node * { made.push_back({}); return made.size() > 5 ? nullptr : &made.back(); }, n); } // expected-error {{what the lambda returns refers to 'made', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
struct Input { SV text; size_t at = 0; };
struct Res { char value; Input rest; };
using P = std::function<std::optional<Res>(Input)>;
std::function<std::optional<Input>(Input)> many(P p) { return [p = std::move(p)](Input in) -> std::optional<Input> { while (auto r = p(in)) in = r->rest; return in; }; }
template <class T> std::vector<T> alt(std::vector<T> all) { return all; }
P first(std::vector<P> all) { return [all = std::move(all)](Input in) -> std::optional<Res> { for (const auto &p : all) if (auto r = p(in)) return r; return std::nullopt; }; }
P one(char c) { return [c](Input in) -> std::optional<Res> { if (in.at < in.text.size() && in.text[in.at] == c) return Res{c, {in.text, in.at + 1}}; return std::nullopt; }; }
bool f1() { int seen = 0; P p = first({one('a'), [&seen](Input in) -> std::optional<Res> { ++seen; return Res{'a', in}; }}); return p(Input{"ab"}).has_value(); }
P bad9() { int seen = 0; return first({one('a'), [&seen](Input in) -> std::optional<Res> { ++seen; return Res{'a', in}; }}); } // expected-error {{what is returned points into 'seen', which does not outlive the function [weavec-safe:escape]}}
struct Options { std::string name; std::function<void()> done; };
struct Task { Options o; void run() const { if (o.done) o.done(); } };
Task make(Options o) { return Task{std::move(o)}; }
void o1() { int n = 0; Task t = make({"a", [&n] { ++n; }}); t.run(); }
Task bad10() { int n = 0; return make({"a", [&n] { ++n; }}); } // expected-error {{'make({"a", [&n] { ++n; }})' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
} // namespace n2
namespace n3 {
using SV = std::string_view;
using Cut = std::function<SV(SV)>;
SV both(const Cut &c WEAVEC_LIFETIMEBOUND, SV in) { SV a = c(in); SV b = c(in); return a.size() > b.size() ? a : b; }
struct Buf { std::string buf; SV operator()(SV s) { buf += s; return buf; } };
size_t f1() { std::string t = "a"; return both(Buf{}, t).size(); } // expected-error {{what 'Buf{}' returns refers to its object, which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
size_t f2() { std::string t = "a"; Buf b; Cut c = b; return both(c, t).size(); } // expected-error {{what 'b' returns refers to its object, which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
size_t f3() { std::string t = "a"; Buf b; Cut c = std::ref(b); return both(c, t).size(); } // expected-error {{what 'std::ref(b)' returns refers to its object, which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
thread_local std::string shared;
SV viaGlobal(SV s) { shared += s; return shared; } // expected-error {{'shared' is a global, which every function can reach, and 'operator+=' may change what it owns [weavec-safe:owner-path]}} // expected-error {{a borrow of 'shared', which is thread_local, is returned, and callers read it as a borrow of what they pass [weavec-safe:escape]}}
size_t f4() { std::string t = "a"; return both(viaGlobal, t).size(); } 
size_t f5() { std::string t = "a"; return both([](SV s) { return viaGlobal(s); }, t).size(); } 
size_t f6() { std::string t = "a"; return both([](SV s) -> SV { shared += s; return shared; }, t).size(); } // expected-error {{'shared' is a global, which every function can reach, and 'operator+=' may change what it owns [weavec-safe:owner-path]}} // expected-error {{a borrow of 'shared', which is thread_local, is returned, and callers read it as a borrow of what they pass [weavec-safe:escape]}}
size_t f7() { std::string t = "a"; std::vector<Cut> cs; std::string b; cs.push_back([&b](SV s) -> SV { b += s; return b; }); return both(cs[0], t).size(); } // expected-error {{what the lambda returns refers to 'b', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}} // expected-error {{what '[&b](SV s) -> SV { b += s; return b; }' returns refers to 'b', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
size_t f8() { std::string t = "a"; std::vector<Cut> cs; std::string b; cs.emplace_back([&b](SV s) -> SV { b += s; return b; }); return both(cs[0], t).size(); } // expected-error {{what the lambda returns refers to 'b', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
size_t f9() { std::string t = "a"; Cut c; std::string b; c = [&b](SV s) -> SV { b += s; return b; }; return both(c, t).size(); } // expected-error {{what the lambda returns refers to 'b', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
struct Obj { std::string b; SV next(SV s) { b += s; return b; } };
size_t f10() { std::string t = "a"; Obj o; Cut c = [&o](SV s) { return o.next(s); }; return both(c, t).size(); } // expected-error {{what the lambda returns refers to 'o.b', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
size_t f11() { std::string t = "a"; Obj o; Cut c = std::bind_front(&Obj::next, &o); return both(c, t).size(); } // expected-error {{what 'std::bind_front(&Obj::next, &o)' returns refers to its object, which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
size_t f12() { std::string t = "a"; std::string b; Cut in = [&b](SV s) -> SV { return b.empty() ? s : b; }; Cut c = [&](SV s) -> SV { SV r = in(s); return r; }; return both(c, t).size(); }
size_t f13() { std::string t = "a"; auto p = std::make_shared<std::string>(); Cut c = [p](SV s) -> SV { *p += s; return *p; }; return both(c, t).size(); } // expected-error {{'*p' is reached through a 'std::shared_ptr', and 'operator+=' may change what it owns [weavec-safe:owner-path]}}
size_t f14() { std::string t = "a"; std::map<int, Cut> m; std::string b; m[1] = [&b](SV s) -> SV { b += s; return b; }; return both(m[1], t).size(); } // expected-error {{what the lambda returns refers to 'b', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
Cut f15(std::string &b WEAVEC_LIFETIMEBOUND) { return [&b](SV s) -> SV { b += s; return b; }; } // expected-error {{what the lambda returns refers to 'b', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
struct S { std::string b; Cut c; S(const S &) = delete; S() { c = [this](SV s) -> SV { b += s; return b; }; } }; // expected-error {{what the lambda returns refers to 'b', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}} // expected-error {{the lambda is kept by 'this->c' and captures 'this' [weavec-safe:escape]}}
size_t f16() { std::string t = "a"; std::string b; std::optional<Cut> c; c = [&b](SV s) -> SV { b += s; return b; }; return both(*c, t).size(); } // expected-error {{what the lambda returns refers to 'b', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
size_t f17() { std::string t = "a"; std::string b; auto l = [&b](SV s) -> SV { b += s; return b; }; Cut c = l; return both(c, t).size(); } // expected-error {{what the lambda returns refers to 'b', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
size_t f18() { std::string t = "a"; std::string b; std::function<SV(const std::string &)> c([&b](const std::string &s) -> SV { b += s; return b; }); return t.size(); } // expected-error {{what the lambda returns refers to 'b', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
size_t f19() { std::string t = "a"; int n = 0; Cut c = [&n](SV s) { ++n; return s.substr(1); }; return both(c, t).size() + (size_t)n; }
size_t f20() { std::string t = "a"; std::map<SV, std::string> seen; Cut c = [&seen](SV s) -> SV { return seen[s]; }; return both(c, t).size(); } // expected-error {{the lambda keeps what 'both' gives it in 'seen', and 'both' may end it before it returns [weavec-safe:escape]}}
struct Pb { std::string *b; SV operator()(SV s) { *b += s; return *b; } }; // expected-error {{'*this->b' is reached through a pointer kept in memory, and 'operator+=' may change what it owns [weavec-safe:owner-path]}}
size_t g1() { std::string t = "a"; std::string b; Cut c = Pb{&b}; return both(c, t).size(); } // expected-error {{what 'Pb{&b}' returns refers to what it refers to, which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
struct W { Cut c; template <class F> explicit W(F f) : c(std::move(f)) {} };
size_t g2() { std::string t = "a"; std::string b; W w([&b](SV s) -> SV { b += s; return b; }); return both(w.c, t).size(); } // expected-error {{what the lambda returns refers to 'b', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}}
size_t g3() { std::string t = "a"; W w([](SV s) { return s.substr(1); }); return both(w.c, t).size(); }
struct Trim { char c = ' '; SV operator()(SV s) const { return !s.empty() && s[0] == c ? s.substr(1) : s; } };
size_t g4() { std::string t = "a"; std::vector<Cut> v{Trim{}, Trim{'x'}}; v.emplace_back(Trim{}); v.push_back(std::bind_front([](int n, SV s) { return s.substr((size_t)n); }, 1)); return both(v[1], t).size(); }
struct Names { std::map<std::string, std::string, std::less<>> m; SV get(SV s) const { auto it = m.find(s); return it == m.end() ? s : SV(it->second); } };
size_t g5() { std::string t = "a"; Names n; Cut c = [&n](SV s) { return n.get(s); }; Cut d = std::bind_front(&Names::get, &n); return both(c, t).size() + both(d, t).size(); }
struct Count { int n = 0; SV operator()(SV s) { ++n; return s; } };
size_t g6() { std::string t = "a"; Cut c = Count{}; return both(c, t).size(); }
using Pick = std::function<const std::string &(const std::vector<std::string> &)>;
size_t g7() { std::vector<std::string> v{"a"}; int n = 0; Pick p = [&n](const std::vector<std::string> &x) -> const std::string & { ++n; return x[0]; }; const std::string &a = p(v); const std::string &b = p(v); return a.size() + b.size(); }
size_t g8() { std::vector<std::string> v{"a"}; std::string s; Pick p = [&s](const std::vector<std::string> &x) -> const std::string & { s = x[0] + "!"; return s; }; const std::string &a = p(v); const std::string &b = p(v); return a.size() + b.size(); }
size_t g9() { std::vector<std::string> v{"a"}; std::vector<std::string> made; Pick p = [&made](const std::vector<std::string> &x) -> const std::string & { made.push_back(x[0] + "!"); return made.back(); }; const std::string &a = p(v); const std::string &b = p(v); return a.size() + b.size(); } // expected-error {{what the lambda returns refers to 'made', which its next call changes, and callers of a 'std::function' take it to refer to what they give [weavec-safe:stale-borrow]}} // expected-error {{'a' was taken from 'made' before the call of 'p', which changes 'made' [weavec-safe:stale-borrow]}}
} // namespace n3
namespace n4 {
using SV = std::string_view;
struct Input { SV text; size_t at = 0; };
struct Res { char value; Input rest; };
using P = std::function<std::optional<Res>(Input)>;
using Q = std::function<Input(Input)>;
using C = std::function<SV(SV)>;
auto m1(Q p) { return [p = std::move(p)](Input in) -> std::optional<Input> { for (int i = 0; i < 3; ++i) in = p(in); return in; }; }
auto m2(P p) { return [p = std::move(p)](Input in) -> std::optional<Input> { while (auto r = p(in)) in = r->rest; return in; }; }
auto m3(C p) { return [p = std::move(p)](SV in) -> SV { for (int i = 0; i < 3; ++i) in = p(in); return in; }; }
size_t m4(const P &p, Input in) { while (auto r = p(in)) in = r->rest; return in.at; }
size_t m5(const Q &p, Input in) { for (int i = 0; i < 3; ++i) in = p(in); return in.at; }
struct Rule { C cut; int n = 0; SV run(SV in) const { SV a = cut(in); SV b = cut(a); return a.empty() ? b : a; } };
struct Two { C a, b; SV run(SV in) const { SV x = a(in); SV y = b(x); SV z = a(y); return x.empty() ? z : y; } };
size_t m6() { std::string t = "a"; std::string buf; Two w; w.a = [](SV s) { return s; }; w.b = [&buf](SV s) -> SV { return buf.empty() ? s : SV(buf); }; SV r = w.run(t); buf = "x"; return r.size(); } // expected-error {{'r' points into 'buf', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
size_t m7() { std::string t = "a"; std::string buf; Two w; w.a = [&buf](SV s) -> SV { buf += "x"; return s; }; w.b = [&buf](SV s) -> SV { return buf.empty() ? s : SV(buf); }; SV r = w.run(t); return r.size(); } // expected-error {{one lambda that 'run' calls returns a view of 'buf', which another changes [weavec-safe:call-alias]}}
size_t m8(const C &a, const C &b WEAVEC_LIFETIMEBOUND, SV in) { SV x = b(in); a(in); return x.size(); } // one
size_t m9() { std::string t = "a", buf; C a = [&buf](SV s) -> SV { buf += "x"; return s; }; C b = [&buf](SV s) -> SV { return buf.empty() ? s : SV(buf); }; return m8(a, b, t); } // expected-error {{one lambda that 'm8' calls returns a view of 'buf', which another changes [weavec-safe:call-alias]}}
size_t m10() { std::string t = "a", buf; C a = [&buf](SV s) -> SV { buf += "x"; return s; }; C b = [&buf](SV s) -> SV { return buf.empty() ? s : SV(buf); }; SV x = b(t); a(t); return x.size(); } // expected-error {{'x' was taken from 'buf' before the call of 'a', which changes 'buf' [weavec-safe:stale-borrow]}}
size_t m11(const std::vector<C> &all, SV in) { SV x = all[0](in); all[1](in); return x.size(); }
size_t m12() { std::string t = "a", buf; std::vector<C> all; all.push_back([&buf](SV s) -> SV { return buf.empty() ? s : SV(buf); }); all.push_back([&buf](SV s) -> SV { buf += "x"; return s; }); return m11(all, t); } // expected-error {{one lambda that 'm11' calls returns a view of 'buf', which another changes [weavec-safe:call-alias]}}
} // namespace n4
