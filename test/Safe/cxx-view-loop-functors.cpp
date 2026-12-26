// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0053, amendment 101: a step of a view whose lambda calls an object of a
// class with a call operator changes what that class's type says it may, and the
// lambda's body only what the type of what it names allows.

#include <ranges>
#include <span>
#include <string>
#include <variant>
#include <vector>
using Value = std::variant<double, std::string>;
class Source { public: virtual Value read(int at) const = 0; virtual ~Source() = default; };
struct Range { int a = 0, b = 0; int size() const { return b - a; } int at(int i) const { return a + i; } };
struct Context { const Source &cells; std::span<const Range> args; };
struct Plain { std::vector<int> rows; std::span<const Range> args; };
class Criterion { public: explicit Criterion(double d) : d_(d) {} bool operator()(const Value &v) const { return v.index() == 0 && d_ > 0; } private: double d_; };
class Text { public: explicit Text(std::string d) : d_(std::move(d)) {} bool operator()(const Value &v) const { return v.index() == 0 && !d_.empty(); } private: Value d_v; std::string d_; };
void use(const Range &);
void f1(const Context &call) { const Range &r = call.args[0]; for (int i : std::views::iota(0, 3) | std::views::filter([&call](int i) { return call.cells.read(i).index() == 0; })) use(r), (void)i; }
void f2(const Context &call) { const Range &r = call.args[0]; const Criterion m(1); for (int i : std::views::iota(0, 3) | std::views::filter([&m](int i) { return m(Value(1.0 * i)); })) use(r), (void)i; }
void f3(const Context &call) { const Range &r = call.args[0]; const Criterion m(1); for (int i : std::views::iota(0, 3) | std::views::filter([&m, &call](int i) { return m(call.cells.read(i)); })) use(r), (void)i; }
void f4(const Context &call) { const Range &r = call.args[0]; const Text m("a"); for (int i : std::views::iota(0, 3) | std::views::filter([&m, &call](int i) { return m(call.cells.read(i)); })) use(r), (void)i; }
void f5(const Context &call) { const Range &r = call.args[0]; for (int i : std::views::iota(0, 3) | std::views::filter([&](int i) { return r.at(i) > call.args[0].size(); })) use(r), (void)i; }
void f6(const Plain &call) { const Range &r = call.args[0]; for (int i : std::views::iota(0, 3) | std::views::filter([&call](int i) { return call.rows[0] > i; })) use(r), (void)i; }
void f7(const Context &call) { const Range &r = call.args[0]; for (int i : std::views::iota(0, 3) | std::views::filter([&](int i) { return call.cells.read(r.at(i)).index() == 0; })) use(r), (void)i; }
// A class with a call operator that changes what it holds, or may.
class Clears { public: explicit Clears(std::vector<Range> &all) : all_(all) {} bool operator()(int) const { all_.clear(); return true; } private: std::vector<Range> &all_; };
class Test { public: virtual ~Test() = default; virtual bool operator()(int) const = 0; };
class Erases final : public Test { public: explicit Erases(std::vector<Range> &all) : all_(all) {} bool operator()(int) const override { all_.clear(); return true; } private: std::vector<Range> &all_; };
struct Counts { int n = 0; bool operator()(int) { return ++n > 1; } };
void g1(std::vector<Range> &all) { const Clears m(all); const Range &r = all[0]; for (int i : std::views::iota(0, 3) | std::views::filter([&m](int i) { return m(i); })) use(r), (void)i; } // expected-error {{'r' was taken from 'all' before the call of the lambda, which changes 'all' [weavec-safe:stale-borrow]}}
void g2(std::vector<Range> &all) { const Clears m(all); const Range &r = all[0]; for (int i : std::views::iota(0, 3) | std::views::filter([m](int i) { return m(i); })) use(r), (void)i; } // expected-error {{'r' was taken from 'all' before the call of the lambda, which changes 'all' [weavec-safe:stale-borrow]}}
void g3(std::vector<Range> &all) { const Erases e(all); const Test &m = e; const Range &r = all[0]; for (int i : std::views::iota(0, 3) | std::views::filter([&m](int i) { return m(i); })) use(r), (void)i; } // expected-error {{'r' was taken from 'all' before the call of the lambda, which changes 'all' [weavec-safe:stale-borrow]}}
void g4(std::vector<Range> &all) { auto f = [&all](int) { all.clear(); return true; }; const Range &r = all[0]; for (int i : std::views::iota(0, 3) | std::views::filter([&f](int i) { return f(i); })) use(r), (void)i; } // expected-error {{'r' was taken from 'all' before the call of the lambda, which changes 'all' [weavec-safe:stale-borrow]}}
void g5(std::vector<Range> &all) { auto f = [&all](int i) { return all.at(0).at(i) > 0; }; const Range &r = all[0]; for (int i : std::views::iota(0, 3) | std::views::filter([&f](int i) { return f(i); })) use(r), (void)i; }
