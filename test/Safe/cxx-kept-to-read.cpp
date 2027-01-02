// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 190: what was made from a reference to `const`, and a
// callback that only reads what it captured, change none of it, wherever they
// are kept.
#include <weavec.h>
#include <memory>
#include <string>
#include <vector>
#include <functional>
#include <map>
#include <string_view>
#include <variant>
struct Table { std::string name; std::vector<std::string> cols; };
struct Op { virtual ~Op() = default; virtual int next() = 0; };
struct Scan : Op { const Table &t; explicit Scan(const Table &t) : t(t) {} int next() override { return int(t.cols.size()); } };
struct Query { std::unique_ptr<Op> plan; std::vector<std::string> cols;
  explicit Query(const Table &f WEAVEC_LIFETIMEBOUND) : plan(std::make_unique<Scan>(f)), cols(f.cols) {}
  Query &join(const Table &o); Query &join2(const Table &o); int run() { return plan->next(); } };
Query &Query::join2(const Table &o) { cols.push_back(o.name); return *this; }
int a(const Table &x, const Table &y) { Query q(x); q.join2(y); return q.run(); }
int b(const Table &x, const Table &y) { Query q(x); q.join(y); return q.run(); }
int c(const std::vector<Table> &x) { Query q(x[0]); q.join(x[1]); return q.run(); }
int d(const std::vector<Table> &x) { Query q(x[0]); q.join2(x[1]); return q.run(); }
int e() { std::vector<Table> x(3); Query q(x[0]); q.join(x[1]); return q.run(); }
int f() { std::vector<Table> x(3); Query q(x[0]); q.join2(x[1]).join(x[0]); return q.run(); }
int g() { std::vector<Table> x(3); Query q(x[0]); x.clear(); return q.run(); } // expected-error {{'q' points into 'x', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct DB { std::map<std::string, Table> all; const Table &get(const std::string &n) const { return all.at(n); } };
int h() { DB db; Query q(db.get("x")); q.join2(db.get("y")).join(db.get("z")); return q.run(); }
struct Mut { std::unique_ptr<Op> plan; explicit Mut(Table &f WEAVEC_LIFETIMEBOUND); int join(const Table &o); };
int i() { std::vector<Table> x(3); Mut q(x[0]); return q.join(x[1]); } // expected-error {{'join' may change 'x' through 'q', which is passed with 'x[1]' [weavec-safe:call-alias]}}
int j(Table &t) { Mut q(t); return q.join(t); } // expected-error {{'join' may change 't' through 'q', which is passed with 't' [weavec-safe:call-alias]}}
struct Cache { std::string name; mutable std::vector<std::string> hits; };
struct Ro { std::unique_ptr<Op> plan; explicit Ro(const Cache &f WEAVEC_LIFETIMEBOUND); int join(const Cache &o); int s(std::string_view x); };
int k(Cache &t) { Ro q(t); return q.join(t); } // expected-error {{'join' may change 't' through 'q', which is passed with 't' [weavec-safe:call-alias]}} // expected-error {{'q' was taken from 't' before the call to 'join', which may change what 't' owns [weavec-safe:stale-borrow]}}
int l(Cache &t) { Ro q(t); return q.s(t.hits[0]); } // expected-error {{'s' may change 't' through 'q', which is passed with 't.hits[0]' [weavec-safe:call-alias]}}
int m(DB &t) { Query q(t.all["x"]); std::string_view s = t.all["x"].name; q.run(); return int(s.size()); }
namespace callbacks {
struct Row { long id; std::string name; };
struct DB { std::map<std::string, std::vector<Row>> all; const std::vector<Row> &get(const std::string &n) const { return all.at(n); } };
struct Router { std::vector<std::function<std::string(int)>> all; void on(std::function<std::string(int)> f) { all.push_back(std::move(f)); } std::string handle(int n) const { for (auto &f : all) return f(n); return {}; } };
int a() { DB db; std::string_view v = db.get("x")[0].name; Router r; r.on([&db](int n) { for (const auto &row : db.get("x")) if (row.id == n) return row.name; return std::string(); }); r.handle(1); return int(v.size()); }
int b() { DB db; std::string_view v = db.get("x")[0].name; Router r; r.on([&db](int n) { return db.get("x")[0].name; }); r.handle(1); return int(v.size()); }
int c() { DB db; std::string_view v = db.get("x")[0].name; Router r; int k = 0; r.on([&k, &db](int n) { ++k; return db.get("x")[0].name; }); r.handle(1); return int(v.size()); }
int d() { DB db; std::string_view v = db.get("x")[0].name; Router r; int k = 0; r.on([&k, &db](int n) { for (const auto &row : db.get("x")) if (row.id == n) return std::string(row.name); ++k; return db.get("x")[0].name; }); r.handle(1); return int(v.size()); }
int e() { DB db; std::string_view v = db.get("x")[0].name; Router r; int k = 0; r.on([&k, &db](int n) { db.all.clear(); return std::string(); }); r.handle(1); return int(v.size()); } // expected-error {{'v' was taken from 'db' before the call to 'handle', which may call the lambda, which changes 'db' [weavec-safe:stale-borrow]}}
struct Req { std::string_view path; }; struct Resp { int s; std::string b; };
struct R2 { std::vector<std::function<Resp(const Req &)>> all; void on(std::function<Resp(const Req &)> f) { all.push_back(std::move(f)); } Resp handle(const Req &q) const { for (auto &f : all) return f(q); return {0, ""}; } };
int f() { DB db; std::string_view v = db.get("x")[0].name; R2 r; int k = 0; r.on([&k, &db](const Req &) { ++k; for (const auto &row : db.get("x")) if (row.id == 2) return Resp{200, row.name}; return Resp{404, "x"}; }); r.handle({"x"}); return int(v.size()); }
using V = std::variant<long, std::string>; struct T { std::vector<std::vector<V>> rows; }; struct D2 { std::map<std::string, T, std::less<>> all; const T &table(std::string_view n) const { if (auto it = all.find(n); it != all.end()) return it->second; throw 1; } };
int g() { D2 db; const std::string &v = std::get<std::string>(db.table("x").rows[0][1]); R2 r; r.on([&db](const Req &) { for (const auto &row : db.table("x").rows) if (std::get<long>(row[0]) == 2) return Resp{200, std::get<std::string>(row[1])}; return Resp{404, "x"}; }); r.handle({"x"}); return int(v.size()); }
int h() { DB db; std::string_view v = db.get("x")[0].name; Router r; const DB &q = db; r.on([&q](int) { return q.get("x")[0].name; }); r.handle(1); return int(v.size()); }
int i() { DB db; std::string_view v = db.get("x")[0].name; Router r; DB &q = db; r.on([&q](int) { q.all["y"]; return std::string(); }); r.handle(1); auto it = q.all.begin(); r.handle(1); return int(v.size()) + (it != q.all.end()); } // expected-error {{'v' was taken from 'db' before the call to 'handle', which may call the lambda, which changes 'db' [weavec-safe:stale-borrow]}} // expected-error {{'it' was taken from 'db' before the call to 'handle', which may call the lambda, which changes 'db' [weavec-safe:stale-borrow]}}
int j() { std::string s = "abc"; std::string_view v = s; Router r; r.on([&s](int) { return s + "x"; }); r.handle(1); return int(v.size()); }
int k() { std::string s = "abc"; std::string_view v = s; Router r; r.on([&s](int) { s += "x"; return s; }); r.handle(1); return int(v.size()); } // expected-error {{'v' was taken from 's' before the call to 'handle', which may call the lambda, which changes 's' [weavec-safe:stale-borrow]}}
int l() { std::string s = "abc"; std::string_view v = s; Router r; r.on([&s](int) { auto f = [&s] { s.clear(); }; f(); return s; }); r.handle(1); return int(v.size()); } // expected-error {{'v' was taken from 's' before the call to 'handle', which may call the lambda, which changes 's' [weavec-safe:stale-borrow]}}
int m() { std::string s = "abc"; std::string_view v = s; Router r; r.on([&s](int) { auto f = [&s] { return s.size(); }; f(); return s; }); r.handle(1); return int(v.size()); }
void grow(std::string &s);
int n() { std::string s = "abc"; std::string_view v = s; Router r; r.on([&s](int) { grow(s); return s; }); r.handle(1); return int(v.size()); } // expected-error {{'v' was taken from 's' before the call to 'handle', which may call the lambda, which changes 's' [weavec-safe:stale-borrow]}}
int o() { std::string s = "abc"; std::string_view v = s; Router r; r.on([&s](int) { std::string &t = s; t.clear(); return s; }); r.handle(1); return int(v.size()); } // expected-error {{'v' was taken from 's' before the call to 'handle', which may call the lambda, which changes 's' [weavec-safe:stale-borrow]}}
struct F { std::function<void()> f; std::string t; void go() const { f(); } };
int q() { F s; std::string x = "a"; std::string_view v = x; s.f = [&x] { x.clear(); }; Router r; r.on([&s](int) { s.go(); return std::string(); }); r.handle(1); return int(v.size()); } // expected-error {{'v' was taken from 'x' before the call to 'handle', which may call the lambda, which changes 'x' [weavec-safe:stale-borrow]}}
int s() { DB db; Router r; r.on([&db](int) { return db.get("x")[0].name; }); std::string_view v = db.get("x")[0].name; db.all.clear(); return int(v.size()); } // expected-error {{'v' points into 'db.all', which 'clear' may have changed [weavec-safe:stale-borrow]}}
std::function<std::string(int)> t() { DB db; return [&db](int) { return db.get("x")[0].name; }; } // expected-error {{what is returned points into 'db', which does not outlive the function [weavec-safe:escape]}}
int u() { std::vector<std::function<std::string()>> all; std::string s = "x"; { std::string t = "y"; all.push_back([&t] { return t; }); } return int(all[0]().size()); } // expected-error {{'all' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
