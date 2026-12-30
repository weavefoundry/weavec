// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 210: what a call that runs lambdas returns is what they
// return: a borrow only of what the type of the result can borrow, and of what
// their bodies return. A struct of views and of references to const structs
// (the context of a handler) writes nothing of what it refers to.
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <variant>
#include <vector>
#include <weavec.h>
namespace w48 {
struct Header { std::string_view name, value; };
struct Request { std::string_view path; std::vector<Header> headers; };
struct Session { std::string user; int visits = 0; };
class Sessions { public: Session &open(std::string_view id); private: std::unordered_map<std::string, Session> all_; };
struct Response { int status; std::string body; };
struct C1 { const Request &request; std::vector<std::string_view> captures; };
struct C2 { const Request &request; Sessions &sessions; };
struct C3 { const Request &request; Sessions &sessions; std::vector<std::string_view> captures; };
bool m1(std::string_view path, C1 &c);
bool m2(std::string_view path, C2 &c);
bool m3(std::string_view path, C3 &c);
void a1(const Request &r) { C1 c{r, {}}; m1(r.path, c); }
void a2(const Request &r, Sessions &s) { C2 c{r, s}; m2(r.path, c); }
void a3(const Request &r, Sessions &s) { C3 c{r, s, {}}; m3(r.path, c); }
Response run(const Request &r, Sessions &s);
Request parse(std::string_view text);
void b1(Sessions &s, const std::string &t) { Request r = parse(t); run(r, s); }
void b2(const std::string &t) { Sessions s; Request r = parse(t); run(r, s); }
void b3(const std::vector<std::string> &ts) { Sessions s; for (const std::string &t : ts) { Request r = parse(t); Response x = run(r, s); } }
void b4(const std::vector<std::string> &ts) { Sessions s; for (std::string t : ts) { auto r = parse(t); Response x = run(r, s); s.open("a").visits++; } }
} // namespace w48
namespace w49 {
struct Header { std::string_view name, value; };
struct Request { std::string_view path; std::vector<Header> headers; };
struct Session { std::string user; int visits = 0; };
class Sessions { public: Session &open(std::string_view id); private: std::unordered_map<std::string, Session> all_; };
struct Response { int status; std::string body; };
struct Err { std::string what; };
struct Ctx { const Request &request; Sessions &sessions; std::vector<std::string_view> captures; };
class Router { public: Response run(const Request &r, Sessions &s) const; void on(std::function<Response(Ctx &)> h) { all_.push_back(std::move(h)); } private: std::vector<std::function<Response(Ctx &)>> all_; };
class R2 { public: Response run(const Request &r, Sessions &s) const { Ctx c{r, s, {}}; c.captures.push_back(r.path); for (auto &h : all_) return h(c); return {}; } private: std::vector<std::function<Response(Ctx &)>> all_; };
std::variant<Request, Err> parse(std::string_view text);
void b1(Sessions &s, const std::string &t, Router &w) { auto p = parse(t); w.run(std::get<Request>(p), s); }
void b2(Sessions &s, const std::string &t, R2 &w) { auto p = parse(t); w.run(std::get<Request>(p), s); }
void b3(Sessions &s, const std::vector<std::string> &ts, R2 &w) { for (std::string t : ts) { auto p = parse(t); w.run(std::get<Request>(p), s); } }
void b4(const std::vector<std::string> &ts) { Sessions s; R2 w; for (std::string t : ts) { auto p = parse(t); w.run(std::get<Request>(p), s); } }
void b5(const std::vector<std::string> &ts) { Sessions s; Router w; w.on([](Ctx &) { return Response{}; }); for (std::string t : ts) { auto p = parse(t); w.run(std::get<Request>(p), s); } }
void b6(const std::vector<std::string> &ts) { Sessions s; Router w; w.on([](Ctx &c) { c.sessions.open(c.request.path).user = c.request.path; return Response{}; }); for (std::string t : ts) { auto p = parse(t); if (std::get_if<Err>(&p)) continue; w.run(std::get<Request>(p), s); } }
} // namespace w49
namespace w50 {
struct Request { std::string_view path; };
struct Sessions { std::vector<std::string> all; };
struct Ctx { const Request &request; Sessions &sessions; std::vector<std::string_view> captures; };
using Next = std::function<int(Ctx &)>;
using Mid = std::function<int(Ctx &, const Next &)>;
class R1 { public: void use(Mid m) { all_.push_back(std::move(m)); } int run(const Request &r, Sessions &s) const { Ctx c{r, s, {}}; for (auto &m : all_) m(c, [](Ctx &) { return 1; }); return 1; } private: std::vector<Mid> all_; };
class R2 { public: void use(Mid m) { all_.push_back(std::move(m)); } int run(const Request &r, Sessions &s) const; private: std::vector<Mid> all_; };
Request parse(std::string_view text);
void b1(const std::string &t) { Sessions s; R1 w; w.use([](Ctx &c, const Next &n) { return n(c); }); Request r = parse(t); w.run(r, s); }
void b2(const std::string &t) { Sessions s; R2 w; w.use([](Ctx &c, const Next &n) { return n(c); }); Request r = parse(t); w.run(r, s); }
void b3(const std::string &t) { Sessions s; R1 w; w.use([](Ctx &c, const Next &n) { return n(c); }); Request r = parse(t); w.run(r, s); w.run(r, s); }
void b4(const std::string &t) { Sessions s; R2 w; w.use([](Ctx &c, const Next &n) { return n(c); }); for (int i = 0; i < 2; ++i) { Request r = parse(t); w.run(r, s); } }
void b5(const std::string &t) { Sessions s; R1 w; w.use([](Ctx &c, const Next &n) { return n(c); }); for (int i = 0; i < 2; ++i) { Request r = parse(t); w.run(r, s); } }
void b6(const std::string &t) { Sessions s; R1 w; Request r = parse(t); w.run(r, s); w.run(r, s); }
} // namespace w50
namespace w51 {
struct Request { std::string_view path; };
struct Sessions { std::vector<std::string> all; };
struct Ctx { const Request &request; Sessions &sessions; std::vector<std::string_view> captures; };
using Next = std::function<int(Ctx &)>;
using Mid = std::function<int(Ctx &, const Next &)>;
class R1 { public: void use(Mid m) { all_.push_back(std::move(m)); } int run(const Request &r, Sessions &s) const { Ctx c{r, s, {}}; for (auto &m : all_) m(c, [](Ctx &) { return 1; }); return 1; } private: std::vector<Mid> all_; };
class R2 { public: void use(Mid m) { all_.push_back(std::move(m)); } int run(const Request &r, Sessions &s) const; private: std::vector<Mid> all_; };
Request parse(std::string_view text);
void other(Ctx &c);
int num(int);
void b1(const std::string &t) { Sessions s; R2 w; w.use([](Ctx &c, const Next &n) { return 1; }); Request r = parse(t); w.run(r, s); }
void b2(const std::string &t) { Sessions s; R2 w; w.use([](Ctx &c, const Next &n) { other(c); return 1; }); Request r = parse(t); w.run(r, s); }
void b3(const std::string &t) { Sessions s; R2 w; w.use(nullptr); Request r = parse(t); w.run(r, s); }
void b4(const std::string &t) { Sessions s; R2 w; Request r = parse(t); w.use([](Ctx &c, const Next &n) { return n(c); }); r = parse(t); w.run(r, s); }
void b5(const std::string &t, R2 &w) { Sessions s; Request r = parse(t); w.run(r, s); }
void b6(const std::string &t) { Sessions s; R2 w; w.use([](Ctx &c, const Next &n) { return 1; }); Request r{t}; w.run(r, s); }
void b7(const std::string &t) { std::vector<int> s; std::function<int(const Request &, std::vector<int> &)> w = [](const Request &c, std::vector<int> &n) { return 1; }; Request r{t}; w(r, s); }
} // namespace w51
namespace w53 {
struct Header { std::string_view name, value; };
struct Q1 { std::string_view path; };
struct Q2 { std::string path; };
struct Q3 { std::string_view path; std::vector<Header> h; };
struct Sessions { std::vector<std::string> all; };
template <class Q> struct C { const Q &request; Sessions &sessions; };
template <class Q> bool m(std::string_view path, C<Q> &c);
void a1(const Q1 &r, Sessions &s) { C<Q1> c{r, s}; m(r.path, c); }
void a2(const Q2 &r, Sessions &s) { C<Q2> c{r, s}; m(r.path, c); }
void a3(const Q3 &r, Sessions &s) { C<Q3> c{r, s}; m(r.path, c); }
void a4(const Q1 &r, Sessions &s) { C<Q1> c{r, s}; m("a", c); }
} // namespace w53
namespace w54 {
struct Fun { int body; };
struct Env; using EnvRef = std::shared_ptr<const Env>;
struct Closure { const Fun *fun; EnvRef env; };
struct Value { std::variant<int, Closure> v; };
struct Env { int name; Value value; EnvRef up; };
Value e1(const Fun &n, const EnvRef &env);
Value e2(const Fun &n, const EnvRef &env) { return Value{Closure{&n, env}}; }
Value e3(const Fun &n, const EnvRef &env) { for (const Env *e = env.get(); e; e = e->up.get()) if (e->name == n.body) return e->value; return Value{1}; }
Value e4(const Fun &n, const EnvRef &env) { return std::visit([&](const auto &x) { return Value{1}; }, env->value.v); }
Value c1(const Fun &n) { return e1(n, std::make_shared<Env>()); }
Value c2(const Fun &n) { return e2(n, std::make_shared<Env>()); }
Value c3(const Fun &n) { return e3(n, std::make_shared<Env>()); }
Value c4(const Fun &n) { return e4(n, std::make_shared<Env>()); }
int d1(const Fun &n) { const Value v = e1(n, nullptr); return std::get<Closure>(v.v).fun->body; }
int d2(const Fun &n) { const Value v = e2(n, nullptr); return std::get<Closure>(v.v).fun->body; }
int d3(const Fun &n) { const Value v = e1(n, std::make_shared<Env>()); return std::get<Closure>(v.v).fun->body; }
} // namespace w54
namespace w55 {
struct L { std::string_view text_; std::size_t at_ = 0; std::string_view now_;
  void a() { const std::size_t from = at_; const auto run = [&](auto test) { while (test(at_)) ++at_; return text_.substr(from, at_ - from); }; now_ = run([](std::size_t x) { return x < 3; }); }
  void b() { const std::size_t from = at_; const auto run = [&] { ++at_; return text_.substr(from, at_ - from); }; now_ = run(); }
  void c() { const std::size_t from = at_; const auto run = [&](bool test) { if (test) ++at_; return text_.substr(from, at_ - from); }; now_ = run(true); }
  void d() { const std::size_t from = at_; const auto run = [&](auto test) { if (test) ++at_; return text_.substr(from, at_ - from); }; now_ = run(true); }
  void e() { const std::size_t from = at_; const auto run = [&, from](auto test) { while (test(at_)) ++at_; return text_.substr(from, at_ - from); }; now_ = run([](std::size_t x) { return x < 3; }); }
  void f() { std::string s = "ab"; const auto run = [&](auto test) { return std::string_view(s); }; now_ = run([](std::size_t x) { return x < 3; }); } // expected-error {{a borrow of 's' is stored in 'this->now_', which outlives it [weavec-safe:escape]}}
  void g() { std::string s = "ab"; const auto run = [&](auto test) { return std::string_view(s); }; now_ = run(1); } // expected-error {{a borrow of 's' is stored in 'this->now_', which outlives it [weavec-safe:escape]}}
};
} // namespace w55
namespace w56 {
struct Fun { int body; };
struct Env; using EnvRef = std::shared_ptr<const Env>;
struct Closure { const Fun *fun; EnvRef env; };
struct Value { std::variant<int, Closure> v; };
struct Env { std::string_view name; Value value; EnvRef up; };
Value e1(const Fun &n, const EnvRef &env);
Value e2(const Fun &n, const EnvRef &env) { return Value{Closure{&n, env}}; }
Value e3(const Fun &n, const EnvRef &env) { for (const Env *e = env.get(); e; e = e->up.get()) if (n.body) return e->value; return Value{1}; }
Value e4(const Fun &n, const EnvRef &env) { return std::visit([&](const auto &x) { return Value{1}; }, env->value.v); }
Value c1(const Fun &n) { return e1(n, std::make_shared<Env>()); }
Value c2(const Fun &n) { return e2(n, std::make_shared<Env>()); }
Value c3(const Fun &n) { return e3(n, std::make_shared<Env>()); }
Value c4(const Fun &n) { return e4(n, std::make_shared<Env>()); }
int d1(const Fun &n) { const Value v = e1(n, nullptr); return std::get<Closure>(v.v).fun->body; }
int d2(const Fun &n) { const Value v = e2(n, nullptr); return std::get<Closure>(v.v).fun->body; }
int d3(const Fun &n) { const Value v = e1(n, std::make_shared<Env>()); return std::get<Closure>(v.v).fun->body; }
} // namespace w56
namespace w57 {
struct Fun { std::string_view p; int body; };
struct Env; using EnvRef = std::shared_ptr<const Env>;
struct Closure { const Fun *fun; EnvRef env; };
struct Value { std::variant<int, Closure> v; };
struct Env { std::string_view name; Value value; EnvRef up; };
Value e1(const Fun &n, const EnvRef &env);
Value e2(const Fun &n, const EnvRef &env) { return Value{Closure{&n, env}}; }
Value e3(const Fun &n, const EnvRef &env) { for (const Env *e = env.get(); e; e = e->up.get()) if (n.body) return e->value; return Value{1}; }
Value e4(const Fun &n, const EnvRef &env) { return std::visit([&](const auto &x) { return Value{1}; }, env->value.v); }
Value c1(const Fun &n) { return e1(n, std::make_shared<Env>()); }
Value c2(const Fun &n) { return e2(n, std::make_shared<Env>()); }
Value c3(const Fun &n) { return e3(n, std::make_shared<Env>()); }
Value c4(const Fun &n) { return e4(n, std::make_shared<Env>()); }
int d1(const Fun &n) { const Value v = e1(n, nullptr); return std::get<Closure>(v.v).fun->body; }
int d2(const Fun &n) { const Value v = e2(n, nullptr); return std::get<Closure>(v.v).fun->body; }
int d3(const Fun &n) { const Value v = e1(n, std::make_shared<Env>()); return std::get<Closure>(v.v).fun->body; }
} // namespace w57
namespace w58 {
struct Fun { std::string_view p; int body; };
struct Env; using EnvRef = std::shared_ptr<const Env>;
struct Closure { const Fun *fun; EnvRef env; };
struct Value { std::variant<int, Closure> v; };
struct Env { int name; Value value; EnvRef up; };
Value e1(const Fun &n, const EnvRef &env);
Value e2(const Fun &n, const EnvRef &env) { return Value{Closure{&n, env}}; }
Value e3(const Fun &n, const EnvRef &env) { for (const Env *e = env.get(); e; e = e->up.get()) if (e->name == n.body) return e->value; return Value{1}; }
Value e4(const Fun &n, const EnvRef &env) { return std::visit([&](const auto &x) { return Value{1}; }, env->value.v); }
Value c1(const Fun &n) { return e1(n, std::make_shared<Env>()); }
Value c2(const Fun &n) { return e2(n, std::make_shared<Env>()); }
Value c3(const Fun &n) { return e3(n, std::make_shared<Env>()); }
Value c4(const Fun &n) { return e4(n, std::make_shared<Env>()); }
int d1(const Fun &n) { const Value v = e1(n, nullptr); return std::get<Closure>(v.v).fun->body; }
int d2(const Fun &n) { const Value v = e2(n, nullptr); return std::get<Closure>(v.v).fun->body; }
int d3(const Fun &n) { const Value v = e1(n, std::make_shared<Env>()); return std::get<Closure>(v.v).fun->body; }
} // namespace w58
namespace w59 {
struct Fun { int body; };
struct Env; using EnvRef = std::shared_ptr<const Env>;
struct Closure { const Fun *fun; EnvRef env; };
struct Value { std::variant<int, Closure> v; };
struct Env { std::string_view name; Value value; EnvRef up; };
struct Node { std::variant<int, Fun> v; };
template <class... F> struct Match : F... { using F::operator()...; };
Value f1(const Node &n, const EnvRef &env) { return std::visit([&](const auto &x) { return Value{1}; }, n.v); }
Value f2(const Node &n, const EnvRef &env) { return std::visit(Match{[&](const Fun &f) { return Value{Closure{&f, env}}; }, [&](const int &) { return Value{1}; }}, n.v); }
Value f3(const Node &n, const EnvRef &env) { return std::visit(Match{[&](const Fun &f) { for (const Env *e = env.get(); e; e = e->up.get()) if (e->name == "a") return e->value; return Value{1}; }, [&](const int &) { return Value{1}; }}, n.v); }
Value f4(const Node &n, const EnvRef &env) { return std::visit(Match{[&](const Fun &f) { return f1(n, env); }, [&](const int &) { return Value{1}; }}, n.v); }
Value c1(const Node &n) { return f1(n, std::make_shared<Env>()); }
Value c2(const Node &n) { return f2(n, std::make_shared<Env>()); }
Value c3(const Node &n) { return f3(n, std::make_shared<Env>()); }
Value c4(const Node &n) { return f4(n, std::make_shared<Env>()); }
int d1(const Node &n) { const Value v = f2(n, nullptr); return std::get<Closure>(v.v).fun->body; }
} // namespace w59
namespace w61 {
struct Fun { int body; };
struct Env; using EnvRef = std::shared_ptr<const Env>;
struct Closure { const Fun *fun; EnvRef env; };
struct Value { std::variant<int, Closure> v; };
struct Env { int name; Value value; EnvRef up; };
struct Node { std::variant<int, Fun> v; };
template <class... F> struct Match : F... { using F::operator()...; };
Value f1(const Node &n, const EnvRef &env) { return std::visit([&](const auto &x) { return Value{1}; }, n.v); }
Value f2(const Node &n, const EnvRef &env) { return std::visit(Match{[&](const Fun &f) { return Value{Closure{&f, env}}; }, [&](const int &) { return Value{1}; }}, n.v); }
Value f3(const Node &n, const EnvRef &env) { return std::visit(Match{[&](const Fun &f) { for (const Env *e = env.get(); e; e = e->up.get()) if (e->name) return e->value; return Value{1}; }, [&](const int &) { return Value{1}; }}, n.v); }
Value f4(const Node &n, const EnvRef &env) { return std::visit(Match{[&](const Fun &f) { return f1(n, env); }, [&](const int &) { return Value{1}; }}, n.v); }
Value c1(const Node &n) { return f1(n, std::make_shared<Env>()); }
Value c2(const Node &n) { return f2(n, std::make_shared<Env>()); }
Value c3(const Node &n) { return f3(n, std::make_shared<Env>()); }
Value c4(const Node &n) { return f4(n, std::make_shared<Env>()); }
int d1(const Node &n) { const Value v = f2(n, nullptr); return std::get<Closure>(v.v).fun->body; }
} // namespace w61
namespace w62 {
struct Fun { int body; };
struct Env; using EnvRef = std::shared_ptr<const Env>;
struct Closure { const Fun *fun; EnvRef env; };
struct Value { std::variant<int, Closure> v; };
struct Env { std::string name; Value value; EnvRef up; };
struct Node { std::variant<int, Fun> v; };
template <class... F> struct Match : F... { using F::operator()...; };
Value f1(const Node &n, const EnvRef &env) { return std::visit([&](const auto &x) { return Value{1}; }, n.v); }
Value f2(const Node &n, const EnvRef &env) { return std::visit(Match{[&](const Fun &f) { return Value{Closure{&f, env}}; }, [&](const int &) { return Value{1}; }}, n.v); }
Value f3(const Node &n, const EnvRef &env) { return std::visit(Match{[&](const Fun &f) { for (const Env *e = env.get(); e; e = e->up.get()) if (e->name == "a") return e->value; return Value{1}; }, [&](const int &) { return Value{1}; }}, n.v); }
Value f4(const Node &n, const EnvRef &env) { return std::visit(Match{[&](const Fun &f) { return f1(n, env); }, [&](const int &) { return Value{1}; }}, n.v); }
Value c1(const Node &n) { return f1(n, std::make_shared<Env>()); }
Value c2(const Node &n) { return f2(n, std::make_shared<Env>()); }
Value c3(const Node &n) { return f3(n, std::make_shared<Env>()); }
Value c4(const Node &n) { return f4(n, std::make_shared<Env>()); }
int d1(const Node &n) { const Value v = f2(n, nullptr); return std::get<Closure>(v.v).fun->body; }
} // namespace w62
namespace w69 {
struct Node; using Ptr = std::unique_ptr<Node>;
struct Fun { std::string_view p; Ptr body; };
struct Node { std::variant<int, Fun> v; };
struct Env; using EnvRef = std::shared_ptr<const Env>;
struct Closure { const Fun *fun; EnvRef env; };
struct Value { std::variant<int, Closure> v; };
struct Env { std::string_view name; Value value; EnvRef up; };
Value e1(const Node &n, const EnvRef &env);
Value c1(const Node &n) { return e1(n, std::make_shared<Env>()); }
Value c2(const Node &n, const EnvRef &env) { return e1(n, std::make_shared<Env>("a", e1(n, env), env)); }
Value c3(const Node &n, const EnvRef &env) { Value f = e1(n, env); const Closure &c = std::get<Closure>(f.v); return e1(*c.fun->body, std::make_shared<Env>(c.fun->p, e1(n, env), c.env)); }
int d1(const Node &n) { const Value v = e1(n, nullptr); return std::get<Closure>(v.v).fun->p.size(); }
int d2(const Node &n) { const Value v = e1(n, EnvRef()); return std::get<Closure>(v.v).fun->p.size(); }
} // namespace w69
namespace w71 {
struct A { std::string s; }; struct B { std::vector<std::string> v; };
using N = std::variant<A, B>;
struct R { std::string_view t; int n = 0; };
template <class... F> struct Match : F... { using F::operator()...; };
R a1(const N &n WEAVEC_LIFETIMEBOUND, const std::string &o) { return std::visit([&](const auto &x) { return R{"a", int(o.size())}; }, n); }
R a2(const N &n WEAVEC_LIFETIMEBOUND, const std::string &o) { return std::visit([&](const auto &x) { return R{o, 1}; }, n); } // expected-error {{what is returned points into 'o', which is not marked WEAVEC_LIFETIMEBOUND [weavec-safe:escape]}}
R a3(const N &n WEAVEC_LIFETIMEBOUND, const std::string &o) { return std::visit(Match{[&](const A &a) { return R{a.s, int(o.size())}; }, [&](const B &b) { return R{b.v[0]}; }}, n); }
R a4(const N &n WEAVEC_LIFETIMEBOUND, const std::string &o) { return std::visit(Match{[&](const A &a) { return R{a.s, int(o.size())}; }, [&](const B &b) { return R{o}; }}, n); } // expected-error {{what is returned points into 'o', which is not marked WEAVEC_LIFETIMEBOUND [weavec-safe:escape]}}
R a5(const std::string &o) { N n; return std::visit(Match{[&](const A &a) { return R{a.s, int(o.size())}; }, [&](const B &b) { return R{o}; }}, n); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
R a7(const N &n) { std::string s = "a"; return std::visit([&](const auto &x) { return R{s}; }, n); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
R a8(const N &n) { std::string s = "a"; return std::visit([s](const auto &x) { return R{s}; }, n); } // expected-error {{what is returned points into a temporary lambda, which does not outlive the function [weavec-safe:escape]}}
R a9(const N &n) { std::string s = "a"; std::string_view v = s; return std::visit([v](const auto &x) { return R{v}; }, n); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
R b1(const N &n) { std::string s = "a"; std::string_view v = s; return std::visit([&](const auto &x) { return R{v}; }, n); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
R b2(const N &n) { std::string s = "a"; auto f = [&](const auto &x) { std::string_view w = s; R r; r.t = w; return r; }; return std::visit(f, n); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
R b3(const N &n) { std::string s = "a"; auto g = [&] { return std::string_view(s); }; auto f = [&](const auto &x) { return R{g()}; }; return std::visit(f, n); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
R b4(std::string_view v, const N &n) { std::string s = "a"; return std::visit([&](const auto &x) { return R{v, int(s.size())}; }, n); }
R b7(const N &n) { std::string s = "a"; R r = std::invoke([&](const auto &x) { return R{s}; }, n); s.clear(); return R{"", int(r.t.size())}; } // expected-error {{'r' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct O { std::string s; R f(const N &n) { return std::visit([&](const auto &x) { return R{s}; }, n); } int g(const N &n) { R r = std::visit([&](const auto &x) { return R{s}; }, n); s.clear(); return r.t.size(); } }; // expected-error {{'r' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int b9(const N &n) { std::map<int, std::string> m; R r = std::visit([&](const auto &x) { return R{m[1]}; }, n); m.erase(1); return r.t.size(); } // expected-error {{'r' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
} // namespace w71
namespace w72 {
struct A { std::string s; }; struct B { std::vector<std::string> v; };
using N = std::variant<A, B>;
struct R { std::string_view t; int n = 0; };
R b1(std::string_view v, const N &n) { return std::visit([&](const auto &x) { return R{v, 1}; }, n); }
R b2(std::string_view v, const N &n) { return std::visit([=](const auto &x) { return R{v, 1}; }, n); }
R b3(std::string_view v, const N &n) { auto f = [&](const N &x) { return R{v, 1}; }; return f(n); }
R b4(std::string_view v, const N &n) { return R{v, int(n.index())}; }
R b5(std::string_view v, const N &n) { return std::invoke([&](const N &x) { return R{v, 1}; }, n); }
R b6(const N &n) { return std::visit([&](const auto &x) { return R{"a", 1}; }, n); }
R b7(R v, const N &n) { return std::visit([&](const auto &x) { return v; }, n); }
} // namespace w72
namespace w73 {
struct A { std::string s; }; struct B { std::vector<std::string> v; };
using N = std::variant<A, B>;
struct R { std::string_view t; int n = 0; };
template <class... F> struct Match : F... { using F::operator()...; };
struct Fu { const std::string &s; R operator()(const B &) const { return R{s}; } };
const std::string &pick(const N &n WEAVEC_LIFETIMEBOUND);
R sub(const N &n WEAVEC_LIFETIMEBOUND);
int c1() { N n; R r = std::visit([&](const auto &x) { return sub(n); }, n); n = A{}; return r.t.size(); } // expected-error {{'r' points into 'n', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
R c2(const N &m) { N n; return std::visit([&](const auto &x, const auto &) { return x; }, std::variant<R>(sub(n)), m); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
R c3() { N n; return std::visit(Match{[](const A &x) { return R{x.s}; }, [](const B &x) { return R{}; }}, n); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
R c4() { N n; return std::visit(Match{[](const A &x) { std::string_view v = x.s; auto w = v; return R{w}; }, [](const B &x) { return R{}; }}, n); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
R c5(const N &n) { std::string s; return std::visit(Match{[](const A &x) { return R{}; }, Fu{s}}, n); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
R c6() { N n; return std::visit(Match{[](const A &x) { R r; r.t = x.s; return r; }, [](const B &x) { return R{}; }}, n); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
R c7() { N n; return std::visit(Match{[](const A &x) { const A &y = x; const A *p = &y; return R{p->s}; }, [](const B &x) { for (const auto &e : x.v) if (e.size()) return R{e}; return R{}; }}, n); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
R c8() { std::tuple<std::string, int> t; return std::apply([](const auto &a, int b) { return R{a, b}; }, t); } // expected-error {{what is returned points into 't', which does not outlive the function [weavec-safe:escape]}}
R c9(std::string_view v) { std::tuple<std::string, int> t; return std::apply([&](const auto &a, int b) { return R{v, b}; }, t); }
R d1(std::string_view v) { std::tuple<std::string_view, std::string> t{v, "a"}; return std::apply([&](auto a, const auto &b) { return R{a, 1}; }, t); } // expected-error {{what is returned points into 't', which does not outlive the function [weavec-safe:escape]}}
R d2(std::string_view v) { std::string s = "a"; std::tuple<std::string_view, int> t{s, 1}; return std::apply([&](auto a, int b) { return R{a, b}; }, t); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
R d3() { std::string s = "a"; return std::invoke([](std::string_view a) { return R{a}; }, s); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
R d4() { std::string s = "a"; return std::invoke([](std::string_view a) { auto f = [a] { return R{a}; }; return f(); }, s); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
R d5() { std::string s = "a"; return std::invoke([](const std::string &a) { auto f = [&] { return R{a}; }; return f(); }, s); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
R d6() { std::string s = "a"; return std::invoke([](const std::string &a) { std::map<int, R> m; m[1] = R{a}; return m[1]; }, s); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
struct P { std::string text; R r; };
R d7() { P p; p.r = R{p.text}; return std::invoke([](const P &a) { return a.r; }, p); } // expected-error {{what is returned points into 'p.text', which does not outlive the function [weavec-safe:escape]}}
R d8(R r) { P p; p.r = r; return std::invoke([](const P &a) { return a.r; }, p); } // expected-error {{what is returned points into 'p', which does not outlive the function [weavec-safe:escape]}}
R d9() { std::string s; std::string_view v; std::invoke([&](const std::string &a) { v = a; return 1; }, s); return std::invoke([&](int) { return R{v}; }, 1); } // expected-error {{the lambda keeps what 'invoke' gives it in 'v', and 'invoke' may end it before it returns [weavec-safe:escape]}} // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
} // namespace w73
