// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 251: what a call returns, or a pointer names, keeps no view
// where its type cannot (`note.body.append(", ").append(text)`), so a lambda
// that is given to a function leaves none of `text` in the object it is made in.
// expected-no-diagnostics
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
struct Note { std::string body; };
struct S0 { bool edit(const std::function<void(Note &)> &f) { f(n_); return true; } Note n_; };
struct J1 { S0 &s; std::vector<std::function<void(S0 &)>> u; void append(std::string_view t) { s.edit([t](Note &n) { n.body.append("a").append(t); }); } };
struct J2 { S0 &s; std::vector<std::function<void(S0 &)>> u; void append(std::string_view t) { s.n_.body.append("a").append(t); } };
struct J3 { std::string b; std::vector<std::function<void(S0 &)>> u; void append(std::string_view t) { b.append("a").append(t); } };
struct J4 { std::string b; std::vector<std::function<void(S0 &)>> u; void append(std::string_view t) { auto f = [t](Note &n) { n.body.append("a").append(t); }; Note n; f(n); } };
struct J5 { std::string b; std::vector<std::function<void(S0 &)>> u; void append(std::string_view t) { auto f = [t](Note &n) { n.body.append("a") += t; }; Note n; f(n); } };
struct J6 { S0 &s; std::vector<std::function<void(S0 &)>> u; void append(std::string_view t) { s.edit([t](Note &n) { std::string &b = n.body.append("a"); b.append(t); }); } };
struct J7 { S0 &s; std::vector<std::function<void(S0 &)>> u; void append(std::string_view t) { s.edit([t](Note &n) { n.body.append(t).append("a"); }); } };
void c1() { S0 s; J1 j{s, {}}; j.append(std::string("abc")); j.append("x"); }
void c2() { S0 s; J2 j{s, {}}; j.append(std::string("abc")); j.append("x"); }
void c3() { J3 j; j.append(std::string("abc")); j.append("x"); }
void c4() { J4 j; j.append(std::string("abc")); j.append("x"); }
void c5() { J5 j; j.append(std::string("abc")); j.append("x"); }
void c6() { S0 s; J6 j{s, {}}; j.append(std::string("abc")); j.append("x"); }
void c7() { S0 s; J7 j{s, {}}; j.append(std::string("abc")); j.append("x"); }
struct Entry { int id = 0; std::string title, body; };
class Store {
public:
  int add(std::string title) { const int id = ++last_; notes_.emplace(id, Entry{id, std::move(title), ""}); return id; }
  bool edit(int id, const std::function<void(Entry &)> &change) { auto it = notes_.find(id); if (it == notes_.end()) return false; change(it->second); return true; }
  std::optional<Entry> remove(int id) { auto n = notes_.extract(id); if (n.empty()) return std::nullopt; return std::move(n.mapped()); }
  void restore(Entry n) { const int id = n.id; notes_.insert_or_assign(id, std::move(n)); }
  std::string body(int id) const { auto it = notes_.find(id); return it == notes_.end() ? "" : it->second.body; }
private:
  std::map<int, Entry> notes_; int last_ = 0;
};
class K1 {
public:
  explicit K1(Store &s) : store_(s) {}
  int add(std::string t) { const int id = store_.add(std::move(t)); undo_.push_back([id](Store &s) { (void)s.remove(id); }); return id; }
private: Store &store_; std::vector<std::function<void(Store &)>> undo_;
};
class K2 {
public:
  explicit K2(Store &s) : store_(s) {}
  bool append(int id, std::string_view text) { std::string before = store_.body(id); bool r = store_.edit(id, [text](Entry &n) { n.body.append("\n").append(text); }); if (r) undo_.push_back([id, old = std::move(before)](Store &s) { (void)s.edit(id, [&old](Entry &n) { n.body = old; }); }); return r; }
private: Store &store_; std::vector<std::function<void(Store &)>> undo_;
};
class K3 {
public:
  explicit K3(Store &s) : store_(s) {}
  bool remove(int id) { auto n = store_.remove(id); if (!n) return false; undo_.push_back([note = std::move(*n)](Store &s) { s.restore(note); }); return true; }
private: Store &store_; std::vector<std::function<void(Store &)>> undo_;
};
struct Request { std::string method, path, body; };
void a(const Request &r) { Store s; K1 j(s); j.add(r.body.substr(0, 2)); }
void b(const Request &r) { Store s; K2 j(s); j.append(1, r.body); }
void c() { Store s; K2 j(s); j.append(1, std::string("abc")); j.append(2, "x"); }
void d() { Store s; K3 j(s); j.remove(1); j.remove(2); }
void e() { Store s; K1 j(s); j.add(std::string("a").substr(0, 1)); j.add("b"); }
void f() { Store s; K2 j(s); auto h = [&j](const Request &r) { return j.append(1, r.body); }; h({"a", "b", "c"}); h(Request{}); }
void g() { Store s; K1 j(s); auto h = [&j](const Request &r) { return j.add(r.body); }; h({"a", "b", "c"}); h(Request{}); }
