// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 205: a member that keeps a view of what another member
// refers to is good again when a function of the class returns.
#include <algorithm>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
using SV = std::string_view;
namespace a {
struct A { std::vector<int> &v; std::span<int> x; A(std::vector<int> &w) : v(w), x(w) {} int go() { v.push_back(1); return x[0]; } }; // expected-error {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
struct A1 { std::vector<int> &v; std::span<int> x; A1(std::vector<int> &w) : v(w) { x = w; } int go() { v.push_back(1); return x[0]; } }; // expected-error {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
struct A2 { std::vector<int> &v; std::span<int> x; A2(std::vector<int> &w) : v(w), x(v) {} int go() { v.push_back(1); return x[0]; } }; // expected-error {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
struct A3 { std::vector<int> &v; std::span<int> x; A3(std::vector<int> &w) : v(w) { x = v; } int go() { v.push_back(1); return x[0]; } }; // expected-error {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
struct A4 { std::vector<int> &v; std::span<int> x; void set() { x = v; } int go() { v.push_back(1); return x[0]; } }; // expected-error {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
struct A5 { std::vector<int> &v; std::span<int> x; explicit A5(std::vector<int> &w) : v(w) { set(); } void set() { x = std::span(v).first(1); } int go() { v.push_back(1); return x[0]; } }; // expected-error {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
struct A6 { std::string &v; SV x; A6(std::string &w) : v(w), x(w) {} std::size_t go() { v += "a"; return x.size(); } }; // expected-error {{'x' points into 'v', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
struct A7 { std::string &v; std::vector<SV> x; void add() { x.push_back(v); } std::size_t go() { v += "a"; return x[0].size(); } }; // expected-error {{'x' points into 'v', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
struct A8 { std::vector<int> &v; std::vector<int>::iterator x; A8(std::vector<int> &w) : v(w), x(w.begin()) {} int go() { v.push_back(1); return *x; } }; // expected-error {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
struct A9 { std::vector<int> &v; int &x; A9(std::vector<int> &w) : v(w), x(w[0]) {} int go() { v.push_back(1); return x; } }; // expected-error {{'w[0]' points into 'w', which 'A9' may change through its member 'v' [weavec-safe:call-alias]}}
struct B1 { std::string &out; SV text; B1(std::string &o, SV t) : out(o), text(t) {} void go() { out += text; text.remove_prefix(1); } };
struct B2 { const std::string &src; SV text; B2(const std::string &o) : src(o), text(o) {} void go() { text = src; text.remove_prefix(1); } };
struct B3 { std::vector<std::string> &v; const std::string *x = nullptr; void go() { x = &v[0]; } };
struct B4 { std::vector<int> &v; std::size_t x = 0; int go() { return std::span(v)[x++]; } };
struct B5 { std::string &v; void go(std::string &o) { SV x = v; o += x; } };
struct B6 { std::vector<std::string> &v; std::vector<SV> seen; void go(SV t) { seen.push_back(t); v.push_back("a"); } };
struct B7 { std::map<std::string, int> *v; SV x; };
}
namespace b {
struct Node { int k; std::string name; };
struct A { std::vector<std::unique_ptr<Node>> &nodes; Node *cur = nullptr; void add() { nodes.push_back(std::make_unique<Node>()); cur = nodes.back().get(); } void pop() { nodes.pop_back(); } };
struct B { std::vector<std::unique_ptr<Node>> &nodes; std::vector<Node *> seen; void add() { nodes.push_back(std::make_unique<Node>()); seen.push_back(nodes.back().get()); } void pop() { seen.pop_back(); nodes.pop_back(); } };
struct Lexer { std::string text; std::size_t pos = 0; SV next() { return SV(text).substr(pos++, 1); } SV peek() const; void refill(); void load() { text = "a"; } void skip(); };
struct C { Lexer &lexer; SV now, then; C(Lexer &l) : lexer(l), now(l.next()), then(l.next()) {} SV advance() { SV t = now; now = then; then = lexer.next(); return t; } };
struct C2 { Lexer &lexer; SV now; void step() { lexer.skip(); now = lexer.peek(); } };
struct C3 { Lexer &lexer; SV now; void step() { now = lexer.next(); lexer.skip(); } };
struct C4 { Lexer &lexer; SV now; void step() { now = lexer.next(); lexer.load(); } }; // expected-error {{'now' keeps a borrow of 'lexer', which 'load' may have changed [weavec-safe:stale-borrow]}}
struct C5 { Lexer &lexer; SV now; void step() { now = lexer.next(); } void load() { lexer.load(); now = {}; } };
struct C6 { Lexer &lexer; SV now; void step() { now = lexer.next(); } void load() { now = {}; lexer.load(); } };
struct C7 { Lexer &lexer; SV now; void step() { now = lexer.next(); } void load() { lexer.load(); step(); } };
struct C8 { Lexer &lexer; SV now; void step() { now = lexer.next(); } char first() const { return now[0]; } char load() { lexer.load(); char c = first(); step(); return c; } }; // expected-error {{'now' points into 'lexer', which 'load' may have changed [weavec-safe:stale-borrow]}}
struct C9 { Lexer &lexer; SV now; void step() { now = lexer.next(); } void load(bool b) { if (b) { lexer.load(); step(); } } };
struct D { std::vector<int> &v; std::optional<std::vector<int>::iterator> at; void first() { at = v.begin(); } void add() { v.push_back(1); at.reset(); } };
struct D2 { std::vector<int> &v; std::optional<std::vector<int>::iterator> at; void first() { at = v.begin(); } void add() { v.push_back(1); } }; // expected-error {{'at' keeps a borrow of 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
struct E { std::map<std::string, int> &m; std::vector<SV> keys; void collect() { for (auto &[k, n] : m) keys.push_back(k); } void clear() { keys.clear(); m.clear(); } };
struct E2 { std::map<std::string, int> &m; std::vector<SV> keys; void collect() { for (auto &[k, n] : m) keys.push_back(k); } void clear() { m.clear(); keys.clear(); } };
struct E3 { std::map<std::string, int> &m; std::vector<SV> keys; void collect() { for (auto &[k, n] : m) keys.push_back(k); } void clear() { m.clear(); } }; // expected-error {{'keys' keeps a borrow of 'm', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct E4 { std::map<std::string, int> &m; std::vector<SV> keys; void collect() { for (auto &[k, n] : m) keys.push_back(k); } void add(std::string s) { m[s] = 1; } };
struct F1 { std::list<int> &l; std::list<int>::iterator at; explicit F1(std::list<int> &x) : l(x), at(x.begin()) {} void drop() { at = l.erase(at); } void put(int n) { l.insert(at, n); } bool done() const { return at == l.end(); } };
struct F2 { std::list<int> &l; std::list<int>::iterator at; explicit F2(std::list<int> &x) : l(x), at(x.begin()) {} void drop() { if (at != l.end()) l.erase(at++); } };
struct G { std::string &out; SV rest; G(std::string &o, SV r) : out(o), rest(r) {} void go() { out += rest.substr(0, 1); rest.remove_prefix(1); } };
struct H2 { std::vector<std::string> *all; std::span<std::string> part; void use() { part = *all; } void grow() { all->push_back("a"); } }; // expected-error {{'this->all' is reached through a pointer kept in memory, and 'push_back' may change what it owns [weavec-safe:owner-path]}}
struct I { std::unique_ptr<std::string> own; SV text; void set(SV s) { text = s; } void change() { *own += "a"; } };
struct J { std::string &buf; std::vector<std::string> args; SV word; void take() { word = SV(buf).substr(1); args.emplace_back(word); } void next() { take(); buf.erase(0, 1); word = buf; } };
struct K { std::string &a, &b; SV x; void set() { x = a; } void grow() { b += "a"; } };
struct C10 { Lexer &lexer; SV now; void step() { now = lexer.next(); } bool more() { if (lexer.pos > 3) return false; now = lexer.next(); return true; } void load() { lexer.load(); more(); } }; // expected-error {{'now' keeps a borrow of 'lexer', which 'load' may have changed [weavec-safe:stale-borrow]}}
struct C11 { Lexer &lexer; SV now; void step() { now = lexer.next(); } void load() { lexer.load(); lexer.skip(); this->step(); } };
struct C12 { Lexer &lexer; SV now; void step() { now = lexer.next(); } void both() { step(); step(); } void load() { lexer.load(); both(); } };
struct C13 { Lexer &lexer; SV now; void step() { now = lexer.next(); } void load() { while (!now.empty()) { lexer.load(); step(); } } };
struct C14 { Lexer &lexer; SV now; void step() { now = lexer.next(); } void load() { while (!now.empty()) lexer.load(); } }; // expected-error {{'now' points into 'lexer', which 'load' may have changed [weavec-safe:stale-borrow]}}
}
namespace c {
struct Lexer { std::string text; std::size_t pos = 0; SV next() { return SV(text).substr(pos++, 1); } void load() { text = "a"; } };
struct A { Lexer *lexer; SV now; explicit A(Lexer *l) : lexer(l) {} void step() { now = lexer->next(); } void load() { lexer->text += "a"; } }; // expected-error {{the address of 'l' is kept by 'lexer', and 'A' only borrows it [weavec-safe:escape]}} // expected-error {{'this->lexer->text' is reached through a pointer kept in memory, and 'operator+=' may change what it owns [weavec-safe:owner-path]}}
struct B { std::unique_ptr<Lexer> lexer; SV now; void step() { now = lexer->next(); } void load() { lexer->load(); } }; // expected-error {{'this->now' would point into 'lexer', a part of the same object [weavec-safe:escape]}}
struct C { std::shared_ptr<Lexer> lexer; SV now; void step() { now = lexer->next(); } void load() { lexer->load(); } }; // expected-error {{'this->now' would point into 'lexer', a part of the same object [weavec-safe:escape]}} // expected-error {{'this->lexer' is reached through a 'std::shared_ptr', and 'load' may change what it owns [weavec-safe:owner-path]}}
struct D { std::span<std::string> all; SV now; void step() { now = all[0]; } void load() { all[0] += "a"; } }; // expected-error {{'now' keeps a borrow of 'all', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
struct E { Lexer &lexer; struct { SV text; int n; } now; void step() { now.text = lexer.next(); } void load() { lexer.load(); now.text = {}; } };
struct F { Lexer &lexer; struct { SV text; int n; } now; void step() { now.text = lexer.next(); } void load() { lexer.load(); } }; // expected-error {{'now' keeps a borrow of 'lexer', which 'load' may have changed [weavec-safe:stale-borrow]}}
struct G { Lexer &lexer; SV now; void step() { now = lexer.next(); } void load() { auto f = [this] { lexer.load(); }; f(); } }; // expected-error {{'now' keeps a borrow of 'lexer', which 'operator()' may have changed [weavec-safe:stale-borrow]}}
struct H { Lexer &lexer; SV now; void step() { now = lexer.next(); } void load() { auto f = [&] { lexer.load(); now = {}; }; f(); } };
struct I { Lexer &lexer; SV now; void step() { now = lexer.next(); } }; void load(I &i) { i.lexer.load(); } // expected-error {{'i.now' keeps a borrow of 'i.lexer', which 'load' may have changed [weavec-safe:stale-borrow]}}
struct J { Lexer &lexer; SV now; void step() { now = lexer.next(); } }; void load(J &i) { i.lexer.load(); i.now = {}; }
struct K0 { Lexer &lexer; SV now; void step() { now = lexer.next(); } }; struct K : K0 { void load() { lexer.load(); } }; // expected-error {{'now' keeps a borrow of 'lexer', which 'load' may have changed [weavec-safe:stale-borrow]}}
struct L { Lexer &lexer; void load() { lexer.load(); } }; struct L1 { L l; SV now; void step() { now = l.lexer.next(); } void load() { l.load(); } };
void clear(Lexer &l) { l.load(); }
struct M { Lexer &lexer; SV now; void step() { now = lexer.next(); } void load() { clear(lexer); } }; // expected-error {{'now' keeps a borrow of 'lexer', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void other(Lexer &l);
struct N { Lexer &lexer; SV now; void step() { now = lexer.next(); } void load() { other(lexer); } };
struct O { Lexer &lexer; SV now; void step() { now = lexer.next(); } void load() { std::string &t = lexer.text; t += "a"; } }; // expected-error {{'now' keeps a borrow of 'lexer', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
struct P { Lexer &lexer; SV now; void step() { now = lexer.next(); } void load() { std::exchange(lexer.text, "a"); } }; // expected-error {{'now' keeps a borrow of 'lexer', which 'exchange' may have changed [weavec-safe:stale-borrow]}}
}
