// RFC 0053 amendments 90 and 91: an aggregate with a callable that a local's
// member function takes is kept by the local; a view or a callable given to an
// object with no place for it (a registrar) is stored in what the object refers
// to.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

using Work = std::function<void()>;
struct J {
  std::string n;
  Work w;
};
struct G {
  void add(J j);
  void run();
  std::vector<J> w;
};
void no1() {
  G g;
  {
    int n = 0;
    J j{"a", [&] { ++n; }};
    g.add(j);
  }
  g.run(); // expected-error {{'g' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
void no2() {
  G g;
  {
    int n = 0;
    J j{"a", [&] { ++n; }};
    g.add(std::move(j));
  }
  g.run(); // expected-error {{'g' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
void no3(G &g) {
  int n = 0;
  J j{"a", [&] { ++n; }};
  g.add(std::move(j)); // expected-error {{a borrow of 'n' is stored in what 'add' keeps, which outlives it [weavec-safe:escape]}}
}
void ok4() {
  int n = 0;
  G g;
  J j{"a", [&] { ++n; }};
  g.add(std::move(j));
  g.run();
}
void ok5() {
  int n = 0;
  G g;
  g.add({"a", [&] { ++n; }});
  g.run();
}
void no6(G &g) {
  int n = 0;
  g.add({"a", [&] { ++n; }}); // expected-error {{a borrow of 'n' is stored in what 'add' keeps, which outlives it [weavec-safe:escape]}}
  g.run();
}
void no7() {
  G g;
  {
    int n = 0;
    g.add({"a", [&] { ++n; }});
  }
  g.run(); // expected-error {{'g' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
void no8() {
  G g;
  std::vector<int> v{1};
  int &r = v[0];
  g.add({"a", [&v] { v.push_back(1); }});
  g.run();
  ++r; // expected-error {{'r' was taken from 'v' before the call to 'add', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
}
void ok9() {
  int n = 0;
  G g;
  g.add(J{.n = "a", .w = [&] { ++n; }});
  g.run();
}
struct Reg {
  G &g;
  void add(J j);
  void put(Work w);
};
void no10(G &g) {
  int n = 0;
  Reg r{g};
  r.add({"a", [&] { ++n; }}); // expected-error {{a borrow of 'n' is stored in what 'add' keeps, which outlives it [weavec-safe:escape]}}
}
void no11(G &g) {
  int n = 0;
  Reg r{g};
  r.put([&] { ++n; }); // expected-error {{the lambda is kept by what 'put' keeps and captures 'n' by reference [weavec-safe:escape]}}
}
void ok12() {
  int n = 0;
  G g;
  Reg r{g};
  r.put([&] { ++n; });
}
struct H {
  void add(const J &j);
  void run();
  std::vector<J> w;
};
void no13(H &g) {
  int n = 0;
  g.add({"a", [&] { ++n; }}); // expected-error {{'{"a", [&] { ++n; }}' holds a callable that uses 'n', and 'add' may keep a copy of it [weavec-safe:escape]}}
}
struct P {
  P *next;
  P &link();
  P &add(J j);
  std::vector<J> w;
};
void no14(P &o) {
  int n = 0;
  P p{&o};
  p.link().add({"a", [&] { ++n; }}); // expected-error {{a borrow of 'n' is stored in what 'add' keeps, which outlives it [weavec-safe:escape]}}
}
struct Q {
  static void add(J j);
  std::vector<J> w;
};
void no15() {
  int n = 0;
  Q q;
  q.add({"a", [&] { ++n; }}); // expected-error {{a borrow of 'n' is stored in what 'add' keeps, which outlives it [weavec-safe:escape]}}
}
void ok17(G &g) {
  int n = 0;
  Reg r{g};
  r.put([n] {});
  r.add({"a", [n] {}});
}
void no18() {
  G g;
  {
    int n = 0;
    Reg r{g};
    r.put([&] { ++n; });
  }
  g.run(); // expected-error {{'g' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
struct W {
  G &app;
  std::vector<Work> hs;
  void on(Work w);
};
void ok19(G &g) {
  int n = 0;
  W w{g};
  w.on([&] { ++n; });
}
struct T {
  G &app;
  void each(const Work &w);
};
void ok20(G &g) {
  int n = 0;
  T w{g};
  w.each([&] { ++n; });
}
void ok21(G &g) {
  int n = 0;
  std::vector<G *> gs{&g};
  Reg r{g};
  r.put([] {});
  gs[0]->run();
}
struct RegV {
  std::vector<std::string_view> &g;
  void put(std::string_view w) { g.push_back(w); }
};
void no31(std::vector<std::string_view> &g) {
  std::string n;
  RegV r{g};
  r.put(n); // expected-error {{a borrow of 'n' is stored in what 'r' refers to, which outlives it [weavec-safe:escape]}}
}
struct RegW {
  std::vector<std::string_view> &g;
  void put(std::string_view w);
};
void RegW::put(std::string_view w) { g.push_back(w); }
void no32(std::vector<std::string_view> &g) {
  std::string n;
  RegW r{g};
  r.put(n); // expected-error {{a borrow of 'n' is stored in what 'r' refers to, which outlives it [weavec-safe:escape]}}
}
class RegX {
public:
  RegX(std::vector<std::string_view> &g) : g(g) {}
  void put(std::string_view w);

private:
  std::vector<std::string_view> &g;
};
void no33(std::vector<std::string_view> &g) {
  std::string n;
  RegX r{g};
  r.put(n); // expected-error {{a borrow of 'n' is stored in what 'r' refers to, which outlives it [weavec-safe:escape]}}
}
void no34() {
  std::vector<std::string_view> g;
  {
    std::string n;
    RegX r{g};
    r.put(n);
  }
  g.size(); // expected-error {{'g' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
void ok35() {
  std::vector<std::string_view> g;
  std::string n;
  RegX r{g};
  r.put(n);
  g.size();
}
void put(RegX r, std::string_view w);
void no36(std::vector<std::string_view> &g) {
  std::string n;
  put(RegX{g}, n); // expected-error {{a borrow of 'n' is stored in what 'RegX{g}' refers to, which outlives it [weavec-safe:escape]}}
}
void no37(std::vector<std::string_view> &g) {
  std::string n;
  RegX r{g};
  put(r, n); // expected-error {{a borrow of 'n' is stored in what 'r' refers to, which outlives it [weavec-safe:escape]}}
}
void put2(RegX &r, std::string_view w);
void no38(std::vector<std::string_view> &g) {
  std::string n;
  RegX r{g};
  put2(r, n); // expected-error {{a borrow of 'n' is stored in what 'r' refers to, which outlives it [weavec-safe:escape]}}
}
void put3(std::vector<std::string_view> *r, std::string_view w);
void no39(std::vector<std::string_view> &g) {
  std::string n;
  put3(&g, n); // expected-error {{a borrow of 'n' is stored in 'g', which outlives it [weavec-safe:escape]}}
}
void put4(RegW r, std::string_view w) { r.g.push_back(w); }
void no310(std::vector<std::string_view> &g) {
  std::string n;
  RegW r{g};
  put4(r, n); // expected-error {{a borrow of 'n' is stored in what 'r' refers to, which outlives it [weavec-safe:escape]}}
}
void put5(std::vector<std::string_view> &g, std::string_view w) {
  g.push_back(w);
}
void no311(std::vector<std::string_view> &g) {
  std::string n;
  put5(g, n); // expected-error {{a borrow of 'n' is stored in 'g', which outlives it [weavec-safe:escape]}}
}
void put6(std::vector<std::string_view> &g, std::string_view w) {
  RegW r{g};
  r.put(w);
}
void no312(std::vector<std::string_view> &g) {
  std::string n;
  put6(g, n); // expected-error {{a borrow of 'n' is stored in 'g', which outlives it [weavec-safe:escape]}}
}
void no313(std::vector<std::string_view> &g) {
  std::string n;
  RegX{g}.put(n); // expected-error {{a borrow of 'n' is stored in what 'RegX{g}' refers to, which outlives it [weavec-safe:escape]}}
}
struct Client {
  std::ostream &o;
  void send(std::string_view w);
  std::string_view last;
};
void ok314(std::ostream &o) {
  std::string n;
  Client c{o};
  c.send(n);
}
struct Signal {
  std::vector<std::function<void(std::string_view)>> hs;
  void emit(std::string_view);
};
struct User {
  Signal &bus;
  std::string_view name;
  void send(std::string_view w);
};
void ok315(Signal &b) {
  std::string n;
  User u{b};
  u.send(n);
}
struct Names {
  std::vector<std::string_view> &all;
  std::string_view last;
  void set(std::string_view w) { last = w; }
  void add(std::string_view w) { helper(w); }
  void helper(std::string_view w) { all.push_back(w); }
};
void ok316(std::vector<std::string_view> &g) {
  std::string n;
  Names b{g};
  b.set(n);
}
void no317(std::vector<std::string_view> &g) {
  std::string n;
  Names b{g};
  b.add(n); // expected-error {{a borrow of 'n' is stored in what 'b' refers to, which outlives it [weavec-safe:escape]}}
}
void ok318(std::vector<std::string_view> &g, std::string_view n) {
  Names b{g};
  b.add(n);
}
struct Tok {
  std::string_view t;
  int k;
};
struct Lex {
  std::string_view s;
  std::vector<Tok> &out;
  void run(std::string_view more);
};
std::vector<Tok> ok319(std::string_view s) {
  std::vector<Tok> out;
  Lex l{s, out};
  l.run(s);
  return out;
}
std::vector<Tok> no320(std::string_view s) {
  std::vector<Tok> out;
  std::string t(s);
  Lex l{s, out};
  l.run(t); // expected-error {{a borrow of 't' is stored in what 'l' refers to, which outlives it [weavec-safe:escape]}}
  return out; // expected-error {{what is returned points into 't', which does not outlive the function [weavec-safe:escape]}}
}
