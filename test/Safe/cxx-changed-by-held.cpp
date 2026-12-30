// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 223: what a call changes through what an object holds.
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <weavec.h>
namespace w153 {
struct Block; using Blocks = std::vector<std::unique_ptr<Block>>;
struct Leaf { std::string text; }; struct Quote { Blocks blocks; };
struct Block { std::variant<Leaf, Quote> node; };
struct Document { Blocks blocks; std::string title; };
class A { std::ostream &out_; const Document &document_;
public: A(std::ostream &out, const Document &d) : out_(out), document_(d) {}
  void write(const Blocks &blocks) { for (const auto &b : blocks) if (const auto *l = std::get_if<Leaf>(&b->node)) out_ << l->text << document_.title; }
  void write2(const Blocks &blocks) { for (const auto &b : blocks) if (const auto *l = std::get_if<Leaf>(&b->node)) out_ << l->text; else if (const auto *q = std::get_if<Quote>(&b->node)) write2(q->blocks); }
  void write3(const Blocks &blocks) { for (const auto &b : blocks) std::visit([&](const auto &n) { put(n); }, std::as_const(*b).node); }
  void write4(const Blocks &blocks) { for (const auto &b : blocks) put(*b); }
private:
  void put(const Block &) { out_ << 1; }
  void put(const Leaf &l) { out_ << l.text; }
  void put(const Quote &q) { write3(q.blocks); }
};
void a1(std::ostream &o, const Document &d) { A(o, d).write(d.blocks); }
void a2(std::ostream &o, const Document &d) { A(o, d).write2(d.blocks); }
void a3(std::ostream &o, const Document &d) { A(o, d).write3(d.blocks); }
void a4(std::ostream &o, const Document &d) { A(o, d).write4(d.blocks); }
void a5(std::ostream &o, const Document &d) { A a(o, d); a.write3(d.blocks); }
class B { std::ostream &out_; Document &document_;
public: B(std::ostream &out, Document &d) : out_(out), document_(d) {}
  void write(const Blocks &blocks) { for (const auto &b : blocks) { document_.blocks.clear(); out_ << b.get(); } } // expected-error {{'b' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
};
void b1(std::ostream &o, Document &d) { B(o, d).write(d.blocks); } // expected-error {{'write' may change 'd' through 'B(o, d)', which is passed with 'd.blocks' [weavec-safe:call-alias]}}
struct Pair { Document &from; Document &to; void move() { to.blocks = std::move(from.blocks); } void clear() { to.blocks.clear(); } std::size_t count(const Blocks &b) const { return from.blocks.size() + b.size(); } void drop(const Blocks &b) { to.blocks.clear(); if (!b.empty() && b[0]) to.title = "x"; } };
void c1(Document &a, Document &b) { Pair p{a, b}; p.drop(a.blocks); } // expected-error {{'drop' may change 'a' through 'p', which is passed with 'a.blocks' [weavec-safe:call-alias]}}
void c2(Document &a, Document &b) { Pair p{a, b}; (void)p.count(a.blocks); }
struct Log { std::string &out; const Document &doc; void add(const Blocks &b) { out += doc.title; if (!b.empty() && b[0]) out += "!"; } void title(const std::string &t) { out.clear(); out += t; } };
void c3(std::string &s, const Document &d) { Log{s, d}.add(d.blocks); }
void c4(std::string &s, const Document &d) { Log{s, d}.title(d.title); }
void c5(Document &d) { Log{d.title, d}.title(d.title); } // expected-error {{'d' is what, or a part of what, 'Log' may change through its member 'out' [weavec-safe:call-alias]}} // expected-error {{'title' may change 'd.title' through 'Log{d.title, d}', which is passed with 'd.title' [weavec-safe:call-alias]}}
void c6(Document &d) { Log{d.title, d}.add(d.blocks); } // expected-error {{'d' is what, or a part of what, 'Log' may change through its member 'out' [weavec-safe:call-alias]}}
std::size_t c7(std::string &s, Document &d) { Log l{s, d}; const auto &first = d.blocks.front(); l.add(d.blocks); return first ? 1 : 0; }
char c8(std::string &s, Document &d) { Log l{s, d}; const std::string_view v = s; l.add(d.blocks); return v.front(); } // expected-error {{'v' points into 's', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
struct Nest { Log log; void run(const Blocks &b) { log.add(b); } };
void c9(std::string &s, const Document &d) { Nest n{{s, d}}; n.run(d.blocks); }
char d1(std::string &s, const Document &d) { Nest n{{s, d}}; std::string_view v = s; n.run(d.blocks); return v.front(); } // expected-error {{'v' points into 's', which the call to 'run' may reach through its object [weavec-safe:stale-borrow]}}
struct Holder { Document *doc; std::string *name; void f(const std::string &t) { *name = "a"; if (t.empty()) *name = "b"; } void g(const std::string &t) { doc->blocks.clear(); if (t.empty()) doc->title = "b"; } }; // expected-error {{'*this->name' is reached through a pointer kept in memory, and 'operator=' may change what it owns [weavec-safe:owner-path]}} // expected-error {{'this->doc->blocks' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}} // expected-error {{'this->doc->title' is reached through a pointer kept in memory, and 'operator=' may change what it owns [weavec-safe:owner-path]}}
void d2(Document &d) { std::string n; Holder h{&d, &n}; h.f(d.title); } // expected-error {{'f' may change 'd' through 'h', which is passed with 'd.title' [weavec-safe:call-alias]}}
void d3(Document &d) { std::string n; Holder h{&d, &n}; h.g(n); } // expected-error {{'g' may change 'n' through 'h', which is passed with 'n' [weavec-safe:call-alias]}}
void d4(Document &d) { std::string n; Holder h{&d, &n}; h.f(n); } // expected-error {{'f' may change 'n' through 'h', which is passed with 'n' [weavec-safe:call-alias]}}
} // namespace w153
