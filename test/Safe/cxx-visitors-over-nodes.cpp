// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 239: a visitor that is given to polymorphic nodes is not
// kept there; a function that hides a borrow of what its object refers to in
// what it was given says so (WEAVEC_ESCAPES).
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

namespace n1 {
struct Stmt; 
struct Visitor { virtual ~Visitor() = default; virtual void visit(Stmt &s) = 0; };
struct Stmt { virtual ~Stmt() = default; virtual void accept(Visitor &v) = 0; };
struct Decl { std::unique_ptr<Stmt> body; int n = 0; };
struct Builder { std::vector<std::unique_ptr<int>> v; int *cur = nullptr; void ret(); };
class Low : Visitor { public: explicit Low(Builder &b) : b_(b) {} void run(Decl &d) { b_.ret(); d.body->accept(*this); b_.ret(); } private: void visit(Stmt &s) override { s.accept(*this); } Builder &b_; };
class LowU : Visitor { public: explicit LowU(Builder &b) : b_(b) {} void run(Decl &d); private: void visit(Stmt &s) override; Builder &b_; };
void t1(std::vector<std::unique_ptr<Decl>> &ds) { for (auto &d : ds) { Builder b; Low l(b); l.run(*d); } }
void t2(Decl &d) { Builder b; Low l(b); l.run(d); }
void t3(Decl &d) { Builder b; LowU l(b); l.run(d); }
void t4(Decl &d) { Builder b; Low l(b); (void)l; }
struct Ty { int k = 0; };
struct Var { Ty type; int id = 0; };
struct Decl2 { std::unique_ptr<Stmt> body; std::vector<Var> ps; int n = 0; };
struct Val { virtual ~Val() = default; Ty type() const; };
struct Build2 { std::vector<std::unique_ptr<Val>> v; Val &argument(std::size_t i); int declareVariable(Ty t); void write(int v, Val &x); };
class Low2 : Visitor { public: explicit Low2(Build2 &b) : b_(b) {} void run(Decl2 &d) { for (std::size_t i = 0; i < d.ps.size(); ++i) define(d.ps[i], b_.argument(i)); d.body->accept(*this); } private: void define(const Var &d, Val &v) { const int x = b_.declareVariable(v.type()); b_.write(x, v); } void visit(Stmt &s) override { s.accept(*this); } Build2 &b_; }; // expected-error {{'define' may change what this object refers to, and 'this->b_.argument(i)' is passed with it [weavec-safe:call-alias]}}
class Low3 : Visitor { public: explicit Low3(Build2 &b) : b_(b) {} void run(Decl2 &d) { b_.argument(0); d.body->accept(*this); } private: void visit(Stmt &s) override { s.accept(*this); } Build2 &b_; Val *r_ = nullptr; };
void t5(Decl2 &d) { Build2 b; Low2 l(b); l.run(d); }
void t6(Decl2 &d) { Build2 b; Low3 l(b); l.run(d); }
} // namespace n1
namespace n2 {
using Rows = std::vector<std::string>;
struct Cmd { virtual ~Cmd() = default; virtual void go() = 0; };
struct Show : Cmd { std::string_view v; explicit Show(std::string_view s) : v(s) {} void go() override {} };
struct Holder { std::vector<std::unique_ptr<Cmd>> list; };
class S1 { public: explicit S1(Rows &r) : r_(r) {} void put(Holder &h) const { h.list.push_back(std::make_unique<Show>(r_[0])); } private: Rows &r_; };
class S2 { public: explicit S2(Rows &r) : r_(r) {} void put(Holder &h) const; private: Rows &r_; };
void S2::put(Holder &h) const { h.list.push_back(std::make_unique<Show>(r_[0])); } // expected-error {{'h.list' would keep a borrow of what 'r_' refers to, which its type does not show, and callers of 'put' do not see it [weavec-safe:escape]}}
class S3 { public: void put(Holder &h) const; private: Rows r_; };
void S3::put(Holder &h) const { h.list.push_back(std::make_unique<Show>(r_[0])); } // expected-error {{'h.list' would keep a borrow of 'r_', which its type does not show, and callers of 'put' do not see it [weavec-safe:escape]}}
class S4 { public: explicit S4(std::string_view r) : r_(r) {} void put(Holder &h) const; private: std::string_view r_; };
void S4::put(Holder &h) const { h.list.push_back(std::make_unique<Show>(r_)); } // expected-error {{'h.list' would keep a borrow of what 'r_' refers to, which its type does not show, and callers of 'put' do not see it [weavec-safe:escape]}}
void u1(Holder &h) { Rows r{"a"}; S1 s(r); s.put(h); } // expected-error {{a borrow of 'r' is stored in 'h', which outlives it [weavec-safe:escape]}}
void u2(Holder &h) { Rows r{"a"}; S2 s(r); s.put(h); } // expected-error {{a borrow of 'r' is stored in 'h', which outlives it [weavec-safe:escape]}}
void u4(Holder &h) { std::string r{"a"}; S4 s(r); s.put(h); } // expected-error {{a borrow of 'r' is stored in 'h', which outlives it [weavec-safe:escape]}}
struct Show2 : Cmd { std::string_view v; void go() override {} };
struct Vw { std::string_view v; };
struct Holder2 { std::vector<std::unique_ptr<Show2>> list; };
class S5 { public: explicit S5(Rows &r) : r_(r) {} void put(Holder2 &h) const { h.list[0]->v = r_[0]; } private: Rows &r_; };
void u5(Holder2 &h) { Rows r{"a"}; S5 s(r); s.put(h); } // expected-error {{a borrow of 'r' is stored in 'h', which outlives it [weavec-safe:escape]}}
class S6 { public: explicit S6(Rows &r) : r_(r) {} void put(std::vector<Vw> &h) const { h[0].v = r_[0]; } private: Rows &r_; };
void u6(std::vector<Vw> &h) { Rows r{"a"}; S6 s(r); s.put(h); } // expected-error {{a borrow of 'r' is stored in 'h', which outlives it [weavec-safe:escape]}}
class S7 { public: explicit S7(Rows &r) : r_(r) {} void put(std::vector<Vw> &h) const; private: Rows &r_; };
void u7(std::vector<Vw> &h) { Rows r{"a"}; S7 s(r); s.put(h); } // expected-error {{a borrow of 'r' is stored in 'h', which outlives it [weavec-safe:escape]}}
class S8 { public: explicit S8(Rows &r) : r_(r) {} void put(Holder &h) const WEAVEC_ESCAPES; private: Rows &r_; };
void S8::put(Holder &h) const { h.list.push_back(std::make_unique<Show>(r_[0])); }
void u8(Holder &h) { Rows r{"a"}; S8 s(r); s.put(h); } // expected-error {{a borrow of 'r' is stored in 'h', which outlives it [weavec-safe:escape]}}
} // namespace n2
