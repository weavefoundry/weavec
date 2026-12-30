// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 158: a node that `extract(it)` took out of a container
// owns its element, and points to nothing where it was.
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>
using A = std::function<void(int&)>;
struct E { std::map<int, A> m; std::map<std::string, std::string> s; std::set<std::string_view> v; std::map<int, std::unique_ptr<int>> o; std::string text;
  A a() { auto e = m.extract(m.begin()); return std::move(e.mapped()); }
  std::string b() { auto e = s.extract(s.begin()); return std::move(e.mapped()); }
  std::string_view c() { auto e = v.extract(v.begin()); return e.value(); }
  const std::string &d() { auto e = s.extract(s.begin()); return e.mapped(); } // expected-error {{what is returned points into 'e', which does not outlive the function [weavec-safe:escape]}}
  std::string_view f() { auto e = s.extract(s.begin()); return e.key(); } // expected-error {{what is returned points into 'e', which does not outlive the function [weavec-safe:escape]}}
  std::string_view g() { std::string_view x; { auto e = s.extract(s.begin()); x = e.key(); } return x; } // expected-error {{'x' points into 'e', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{what is returned points into 'e', which does not outlive the function [weavec-safe:escape]}}
  std::unique_ptr<int> h() { auto e = o.extract(o.begin()); return std::move(e.mapped()); }
  int i() { auto it = o.begin(); int &r = *it->second; auto e = o.extract(it); e = {}; return r; } // expected-error {{'r' points into 'o', which 'extract' may have changed [weavec-safe:stale-borrow]}}
  int j() { auto it = o.begin(); auto e = o.extract(it); return *it->second; } // expected-error {{'it' points into 'o', which 'extract' may have changed [weavec-safe:stale-borrow]}}
};
std::string_view l() { std::string t = "abc"; std::set<std::string_view> v{t}; auto e = v.extract(v.begin()); return e.value(); } // expected-error {{what is returned points into 'v', which does not outlive the function [weavec-safe:escape]}}
int m() { std::map<int, A> v; { int x = 0; v[1] = [&](int &i) { i = x; }; } auto e = v.extract(v.begin()); int z = 0; e.mapped()(z); return z; } // expected-error {{'v' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}} expected-error {{'e' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
A n() { std::map<int, A> v; int x = 0; v[1] = [&](int &i) { i = x; }; auto e = v.extract(v.begin()); return std::move(e.mapped()); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
