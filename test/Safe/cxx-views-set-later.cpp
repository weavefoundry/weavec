// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 238: a view that a member function sets later, from what
// a reference beside it leads to; and what a binder was given of one.
#include <any>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

namespace n1 {
using Rows = std::vector<std::string>;
struct Row { int n; std::string s; };
class B1 { public: explicit B1(Rows &r); void go(); private: std::string_view f_; };
class B2 { public: explicit B2(Rows &r); void go(); private: Rows &r_; std::string_view f_; };
class B3 { public: explicit B3(Rows &r); void go(); private: Rows &r_; const std::string *f_; };
class B4 { public: explicit B4(Rows &r); void go(); private: Rows &r_; const std::string &f_; };
class B5 { public: explicit B5(std::vector<Row> &r); void go(); private: std::vector<Row> &r_; Row &f_; };
class B6 { public: explicit B6(const Rows &r); void go(); private: const Rows &r_; std::string_view f_; };
class B7 { public: explicit B7(std::string &r); void go(); private: std::string &r_; std::string_view f_; };
void b1() { Rows r; B1 a(r); r.clear(); a.go(); } // expected-error {{'a' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void b2() { Rows r; B2 a(r); r.clear(); a.go(); } // expected-error {{'a' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void b3() { Rows r; B3 a(r); r.clear(); a.go(); } // expected-error {{'a' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void b4() { Rows r; B4 a(r); r.clear(); a.go(); } // expected-error {{'a' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void b5() { std::vector<Row> r; B5 a(r); r.clear(); a.go(); } // expected-error {{'a' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void b6() { Rows r; B6 a(r); r.clear(); a.go(); } // expected-error {{'a' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void b7() { std::string r; B7 a(r); r.clear(); a.go(); } // expected-error {{'a' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
} // namespace n1
namespace n2 {
using Rows = std::vector<std::string>;
class B1 { public: explicit B1(Rows &r) : r_(r) {} void set(); void go(); private: Rows &r_; std::string_view f_; };
class B2 { public: explicit B2(Rows &r) : r_(r) {} void set() { f_ = r_[0]; } void go(); private: Rows &r_; std::string_view f_; };
class B3 { public: explicit B3(Rows &r); void set() { f_ = r_[0]; } void go(); private: Rows &r_; std::string_view f_; };
class B4 { public: explicit B4(Rows &r) : r_(r) {} void set() { f_ = std::string_view(r_[0]); } void go(); private: Rows &r_; std::any f_; }; // expected-error {{'this->f_' would keep a borrow of what 'r_' owns, which the type of the object does not show [weavec-safe:escape]}}
class B5 { public: explicit B5(Rows &r) : r_(r) {} void set() { f_ = std::bind_front([](std::string_view) {}, std::string_view(r_[0])); } void go(); private: Rows &r_; std::function<void()> f_; }; // expected-error {{'this->f_' would keep a borrow of what 'r_' owns, which the type of the object does not show [weavec-safe:escape]}}
class B6 { public: explicit B6(Rows &r) : r_(r), f_(std::string_view(r[0])) {} void go(); private: Rows &r_; std::any f_; }; // expected-error {{'f_' would keep a borrow of the parameter 'r', which the type of the object does not show [weavec-safe:escape]}}
class B7 { public: explicit B7(Rows &r) : r_(r) {} void set() { f_.emplace_back(std::string_view(r_[0])); } void go(); private: Rows &r_; std::vector<std::any> f_; }; // expected-error {{'this->f_' would keep a borrow of what 'r_' owns, which the type of the object does not show [weavec-safe:escape]}}
class B8 { public: void set(std::string_view s) { f_ = s; } void go(); private: std::any f_; }; // expected-error {{'this->f_' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
void b1() { Rows r; B1 a(r); a.set(); r.clear(); a.go(); } // expected-error {{'a' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void b2() { Rows r; B2 a(r); a.set(); r.clear(); a.go(); } // expected-error {{'a' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void b3() { Rows r; B3 a(r); a.set(); r.clear(); a.go(); } // expected-error {{'a' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct Tok { int kind = 0; std::string_view text; };
class Lexer { public: explicit Lexer(std::string t) : t_(std::move(t)) {} Tok next() { return {1, t_}; } void reset(std::string t) { t_ = std::move(t); } int line = 0; private: std::string t_; };
class Parser { public: explicit Parser(Lexer &l) : l_(l) {} int parse() { cur_ = l_.next(); return cur_.kind; } int kind() { return static_cast<int>(cur_.text.size()); } private: Lexer &l_; Tok cur_; };
class ParserU { public: explicit ParserU(Lexer &l) : l_(l) {} int parse(); int kind() const; private: Lexer &l_; Tok cur_; };
int p1() { Lexer l("a"); Parser p(l); int n = p.parse(); l.line = 3; n += p.parse(); return n; }
int p2() { Lexer l("a"); Parser p(l); p.parse(); l.reset("b"); return p.kind(); } // expected-error {{'p' points into 'l.t_', which 'reset' may have changed [weavec-safe:stale-borrow]}}
int p3() { Lexer l("a"); ParserU p(l); int n = p.parse(); l.line = 3; n += p.parse(); return n; }
int p4() { Lexer l("a"); ParserU p(l); p.parse(); l.reset("b"); return p.kind(); } // expected-error {{'p' points into 'l.t_', which 'reset' may have changed [weavec-safe:stale-borrow]}}
int p5(Parser &p) { return p.parse() + p.kind(); }
int p6() { Lexer l("a"); Parser p(l); return p5(p); }
int p7() { Lexer l("a"); ParserU p(l); return p.parse() + p.kind() + p.parse(); }
class Scan { public: Scan(std::string_view t, std::vector<std::string> &names) : t_(t), names_(names) {} void go() { names_.push_back(std::string(t_)); t_ = {}; } private: std::string_view t_; std::vector<std::string> &names_; };
class ScanU { public: ScanU(std::string_view t, std::vector<std::string> &names) : t_(t), names_(names) {} void go(); private: std::string_view t_; std::vector<std::string> &names_; };
void s1(std::string_view t) { std::vector<std::string> n; Scan s(t, n); s.go(); n.clear(); s.go(); n.clear(); }
void s2(std::string_view t) { std::vector<std::string> n; ScanU s(t, n); s.go(); n.size(); s.go(); }
} // namespace n2
namespace n3 {
using Rows = std::vector<std::string>;
class B1 { public: explicit B1(Rows &r) : r_(r) {} void set(); void go(); private: Rows &r_; std::string_view f_; };
struct Tok { int kind = 0; std::string_view text; };
class Lexer { public: explicit Lexer(std::string t) : t_(std::move(t)) {} Tok next() { return {1, t_}; } void reset(std::string t) { t_ = std::move(t); } int line = 0; private: std::string t_; };
class ParserU { public: explicit ParserU(Lexer &l) : l_(l) {} int parse(); int kind() const; private: Lexer &l_; Tok cur_; };
int p7() { Lexer l("a"); ParserU p(l); int n = p.parse(); n += p.kind(); n += p.parse(); return n; }
int p8() { Lexer l("a"); ParserU p(l); return p.parse() + p.parse(); }
int p9() { Lexer l("a"); ParserU p(l); return p.kind() + p.parse(); }
class ParserV { public: explicit ParserV(Lexer &l); int parse(); int kind() const; private: Lexer &l_; Tok cur_; };
int q8() { Lexer l("a"); ParserV p(l); return p.parse() + p.parse(); }
int q9() { Lexer l("a"); ParserV p(l); return p.kind() + p.parse(); }
void q1(int a, int b);
void q2() { Lexer l("a"); ParserV p(l); q1(p.kind(), p.parse()); }
void q3(ParserV &p) { q1(p.kind(), p.parse()); }
} // namespace n3
namespace n4 {
using Rows = std::vector<std::string>;
class B1 { public: explicit B1(Rows &r) : r_(r) {} void set(); void go(); private: Rows &r_; std::string_view f_; };
void d1() { Rows r{"a"}; auto b = std::bind_front([](std::string_view) {}, std::string_view(r[0])); r.clear(); b(); } // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void d2(Rows &r) { auto b = std::bind_front([](std::string_view) {}, std::string_view(r[0])); r.clear(); b(); } // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class D3 { Rows &r; public: explicit D3(Rows &q) : r(q) {} void go() { auto b = std::bind_front([](std::string_view) {}, std::string_view(r[0])); r.clear(); b(); } }; // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class D4 { Rows r; public: void go() { auto b = std::bind_front([](std::string_view) {}, std::string_view(r[0])); r.clear(); b(); } }; // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class D5 { Rows &r; public: explicit D5(Rows &q) : r(q) {} void go() { std::string_view s = r[0]; auto b = std::bind_front([](std::string_view) {}, s); r.clear(); b(); } }; // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class D6 { Rows &r; public: explicit D6(Rows &q) : r(q) {} void go() { std::string_view s = r[0]; std::function<void()> b = std::bind_front([](std::string_view) {}, s); r.clear(); b(); } }; // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class D7 { Rows &r; public: explicit D7(Rows &q) : r(q) {} void go() { std::string_view s = r[0]; std::function<void()> b; b = std::bind([](std::string_view) {}, s); r.clear(); b(); } }; // expected-error {{'b' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class D8 { Rows &r; public: explicit D8(Rows &q) : r(q) {} std::function<void()> go() { std::string_view s = r[0]; return std::bind([](std::string_view) {}, s); } }; // expected-error {{the callable that is returned captures 'r' by reference, and its type does not show it [weavec-safe:escape]}}
} // namespace n4
