// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify=expected,early -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify=expected,late -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cxx -std=c++2c -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify=expected,late -Xclang -verify-ignore-unexpected=note %s
//
// The same functions in several language modes. Since C++23 'return p;' moves
// from the local, of any type, which the syntax tree says with a conversion
// that the rules see through; and the temporaries of the range of a loop live
// as long as the loop does (P2718), each of them for itself (RFC 0053,
// amendment 260).

#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
#include <weavec/generator.h>

namespace given_pointers {
struct J {
  int n = 0;
  std::vector<J> kids;
};
struct A {
  std::vector<J> own;
  J one;
  J *p = nullptr;
  J *same(J *at) const { return at; }
  J *mine(J *at) { return at->n ? at : &one; }
  J *first(J *at) { return own.empty() ? at : &own[0]; }
  J *held(J *at) { return at->n ? at : p; }
  J *kid(J *at) const { return at->kids.empty() ? at : &at->kids[0]; }
  J *loop(J *at) const {
    while (at && !at->kids.empty())
      at = &at->kids[0];
    return at;
  }
  J *local(J *at) {
    J *r = at;
    if (at->n)
      r = &one;
    return r;
  }
  J *through(J *at) { return local(at); }
};
int u(J *);
int a1(J &d) {
  J *at = A().same(&d);
  return at ? at->n : 0;
}
int a2(J &d) {
  J *at = A().kid(&d);
  return at ? at->n : 0;
}
int a3(J &d) {
  J *at = A().loop(&d);
  return at ? at->n : 0;
}
int b1(J &d) {
  J *at = A().mine(&d);
  // expected-error@+1 {{'at' points into a temporary 'A', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return at ? at->n : 0;
}
int b2(J &d) {
  J *at = A().first(&d);
  // expected-error@+1 {{'at' points into a temporary 'A', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return at ? at->n : 0;
}
int b3(J &d) {
  J *at = A().local(&d);
  // expected-error@+1 {{'at' points into a temporary 'A', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return at ? at->n : 0;
}
int b4(J &d) {
  J *at = A().through(&d);
  // expected-error@+1 {{'at' points into a temporary 'A', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return at ? at->n : 0;
}
int b5(A &a) {
  J *at = a.same(&a.own[0]);
  a.own.clear();
  // expected-error@+1 {{'at' points into 'a.own', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return at->n;
}
int b6(A &a, std::vector<J> &v) {
  J *at = a.same(&v[0]);
  v.clear();
  // expected-error@+1 {{'at' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return at->n;
}
int a4(A &a, std::vector<J> &v) {
  J *at = a.same(&v[0]);
  a.own.clear();
  return at->n;
}
int b7(A &a, std::vector<J> &v) {
  J *at = a.first(&v[0]);
  a.own.clear();
  // expected-error@+1 {{'at' points into 'a.own', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return at->n;
}
int b8(A &a, std::vector<J> &v) {
  J *at = a.loop(&v[0]);
  v.clear();
  // expected-error@+1 {{'at' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return at->n;
}
int b9(A &a) {
  J t;
  J *at = nullptr;
  {
    J s;
    at = a.same(&s);
  }
  // expected-error@+1 {{'at' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return at->n + t.n;
}
J *b10(const A &a) {
  J s;
  // expected-error@+1 {{a pointer to 's' is returned, and it does not outlive the function [weavec-safe:escape]}}
  return a.same(&s);
}
J *b11(J *x) {
  A a;
  // expected-error@+1 {{a pointer to 'a.one' is returned, and it does not outlive the function [weavec-safe:escape]}}
  return a.mine(x);
}
J *a5(J *x WEAVEC_LIFETIMEBOUND) {
  A a;
  return a.same(x);
}
int b12(std::vector<J> &v) {
  A a;
  J *at = a.same(a.loop(&v[0]));
  v.push_back({});
  // expected-error@+1 {{'at' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  return at->n;
}
} // namespace given_pointers

namespace returned_names {
struct J {
  int n = 0;
};
int *b1() {
  int x = 1;
  int *p = &x;
  // expected-error@+1 {{a pointer to 'x' is returned, and it does not outlive the function [weavec-safe:escape]}}
  return p;
}
J *b2(std::vector<J> v) {
  J *p = &v[0];
  // expected-error@+1 {{what is returned points into 'v', which does not outlive the function [weavec-safe:escape]}}
  return p;
}
std::string_view b3() {
  std::string s = "a";
  std::string_view v = s;
  // expected-error@+1 {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
  return v;
}
std::span<int> b4() {
  std::vector<int> s{1};
  std::span<int> v = s;
  // expected-error@+1 {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
  return v;
}
const char *b5(std::string s) {
  const char *p = s.c_str();
  // expected-error@+1 {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
  return p;
}
std::string_view b6(const std::string &s) {
  std::string t = s;
  std::string_view v = t;
  v.remove_prefix(1);
  // expected-error@+1 {{what is returned points into 't', which does not outlive the function [weavec-safe:escape]}}
  return v;
}
struct V {
  std::string_view a;
};
V b7() {
  std::string s;
  V v{s};
  // expected-error@+1 {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
  return v;
}
std::vector<int>::iterator b8() {
  std::vector<int> v{1};
  auto it = v.begin();
  // expected-error@+1 {{what is returned points into 'v', which does not outlive the function [weavec-safe:escape]}}
  return it;
}
int *b9(std::vector<int> &v) {
  int *p = &v[0];
  v.push_back(1);
  // expected-error@+1 {{'p' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  return p;
}
auto b10() {
  int x = 1;
  auto f = [&x] { return x; };
  // expected-error@+1 {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
  return f;
}
int &b11() {
  int x = 1;
  int &r = x;
  // expected-error@+1 {{a reference to 'x' is returned, and it does not outlive the function [weavec-safe:escape]}}
  return r;
}
std::pair<int *, int> b12() {
  int x = 1;
  std::pair<int *, int> p{&x, 1};
  // expected-error@+1 {{'p' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
  return p;
}
int *a1(std::vector<int> &v WEAVEC_LIFETIMEBOUND) {
  int *p = &v[0];
  return p;
}
} // namespace returned_names

namespace loops {
struct Doc {
  std::vector<std::string> l;
  const std::vector<std::string> &lines() const WEAVEC_LIFETIMEBOUND {
    return l;
  }
  std::string_view text() const WEAVEC_LIFETIMEBOUND { return l[0]; }
};
Doc load();
struct Words {
  std::string_view t;
  struct It {
    std::string_view t;
    char operator*() const { return t[0]; }
    It &operator++() {
      t.remove_prefix(1);
      return *this;
    }
    bool operator!=(const It &o) const { return t.size() != o.t.size(); }
  };
  It begin() const { return {t}; }
  It end() const { return {t.substr(t.size())}; }
};
Words words(std::string_view t WEAVEC_LIFETIMEBOUND) { return {t}; }
int a1() {
  int n = 0;
  // early-error@+1 {{'load().lines()' points into a temporary 'Doc', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  for (const std::string &s : load().lines())
    n += static_cast<int>(s.size());
  return n;
}
int a2(std::string a) {
  int n = 0;
  // early-error@+1 {{'words(a + "x")' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  for (char c : words(a + "x"))
    n += c;
  return n;
}
int a3() {
  int n = 0;
  // early-error@+1 {{'load().text()' points into a temporary 'Doc', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  for (char c : load().text())
    n += c;
  return n;
}
int a4() {
  int n = 0;
  // early-error@+1 {{'std::string_view(std::string("abc"))' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  for (char c : std::string_view(std::string("abc")))
    n += c;
  return n;
}
int a5() {
  int n = 0;
  for (auto &[k, v] : std::map<int, std::string>{{1, "a"}})
    n += k + static_cast<int>(v.size());
  return n;
}
int a6() {
  int n = 0;
  // early-error@+1 {{'std::optional(std::vector{1, 2}).value()' points into a temporary 'std::optional<std::vector<int>>', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  for (int x : std::optional(std::vector{1, 2}).value())
    n += x;
  return n;
}
int b1() {
  std::string_view v = load().text();
  // expected-error@+1 {{'v' points into a temporary 'Doc', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return static_cast<int>(v.size());
}
int b2() {
  int n = 0;
  const std::string *p = nullptr;
  // early-error@+1 {{'load().lines()' points into a temporary 'Doc', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  for (const std::string &s : load().lines())
    p = &s;
  // late-error@+1 {{'p' points into a temporary 'Doc', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return n + static_cast<int>(p->size());
}
int b3() {
  std::string_view last;
  // early-error@+1 {{'load().lines()' points into a temporary 'Doc', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  for (const std::string &s : load().lines())
    last = s;
  // late-error@+1 {{'last' points into a temporary 'Doc', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return static_cast<int>(last.size());
}
} // namespace loops

namespace extended {
struct Doc {
  std::vector<std::string> l;
  const std::vector<std::string> &lines() const WEAVEC_LIFETIMEBOUND {
    return l;
  }
  std::string_view text() const WEAVEC_LIFETIMEBOUND { return l[0]; }
};
Doc load();
weavec::generator<std::string_view>
words(std::string_view t WEAVEC_LIFETIMEBOUND) {
  while (!t.empty()) {
    co_yield t.substr(0, 1);
    t.remove_prefix(1);
  }
}
int a1() {
  int n = 0;
  // early-error@+1 {{'words(std::string("a b") + " c")' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  for (std::string_view w : words(std::string("a b") + " c"))
    n += static_cast<int>(w.size());
  return n;
}
int a2() {
  int n = 0;
  // early-error@+1 {{'words(load().text())' points into a temporary 'Doc', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  for (std::string_view w : words(load().text()))
    n += static_cast<int>(w.size());
  return n;
}
int a3(std::string s) {
  int n = 0;
  for (std::string_view w : words(s))
    n += static_cast<int>(w.size());
  return n;
}
int b1() {
  std::string_view last;
  // early-error@+1 {{'words(std::string("a b") + " c")' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  for (std::string_view w : words(std::string("a b") + " c"))
    last = w;
  // late-error@+1 {{'last' points into a temporary 'std::string', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return static_cast<int>(last.size());
}
int b2(std::string s) {
  int n = 0;
  // expected-error@+1 {{the loop over 'words(s)' continues after 'operator+=' may have changed 's' [weavec-safe:stale-borrow]}}
  for (std::string_view w : words(s)) {
    s += "x";
    // expected-error@+1 {{'w' points into 's', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
    n += static_cast<int>(w.size());
  // expected-error@+1 {{the loop over 'words(s)' continues after 'operator+=' may have changed 's' [weavec-safe:stale-borrow]}}
  }
  return n;
}
struct Wrap {
  std::vector<std::string> &v;
  std::vector<std::string> &items() const { return v; }
};
int b3(std::vector<std::string> v) {
  int n = 0;
  // expected-error@+1 {{the loop over 'Wrap{v}.items()' continues after 'push_back' may have changed 'v' [weavec-safe:stale-borrow]}}
  for (std::string &s : Wrap{v}.items()) {
    v.push_back("a");
    // expected-error@+1 {{'s' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
    n += static_cast<int>(s.size());
  }
  return n;
}
struct Cur {
  std::vector<std::string> *v;
  const std::string *begin() const { return &(*v)[0]; }
  const std::string *end() const { return begin() + 1; }
};
Cur over(std::vector<std::string> *v WEAVEC_LIFETIMEBOUND) { return {v}; }
int b4(std::vector<std::string> v) {
  int n = 0;
  // early-error@+1 {{'words((*over(&v).begin()) + "a")' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  for (std::string_view s : words((*over(&v).begin()) + "a")) {
    v.clear();
    n += static_cast<int>(s.size());
  }
  return n;
}
int b5(std::vector<std::string> v) {
  int n = 0;
  // expected-error@+1 {{the loop over 'words(*over(&v).begin())' continues after 'clear' may have changed 'v' [weavec-safe:stale-borrow]}}
  for (std::string_view s : words(*over(&v).begin())) {
    v.clear();
    // expected-error@+1 {{'s' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
    n += static_cast<int>(s.size());
    // expected-error@+1 {{the loop over 'words(*over(&v).begin())' continues after 'clear' may have changed 'v' [weavec-safe:stale-borrow]}}
  }
  return n;
}
struct Ref {
  const std::string &s;
  int n;
};
int a4() {
  const Ref &r = Ref{std::string("abc"), 1};
  return static_cast<int>(r.s.size()) + r.n;
}
int a5() {
  const Ref r{std::string("abc"), 1};
  return static_cast<int>(r.s.size()) + r.n;
}
const std::string *b6() {
  const std::string *p;
  {
    const Ref r{std::string("abc"), 1};
    p = &r.s;
  }
  // expected-error@+1 {{'p' points into a temporary 'std::string', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return p;
}
int b7() {
  const std::string *p;
  {
    const Ref r{std::string("abc"), 1};
    p = &r.s;
  }
  // expected-error@+1 {{'p' points into a temporary 'std::string', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return static_cast<int>(p->size());
}
} // namespace extended
