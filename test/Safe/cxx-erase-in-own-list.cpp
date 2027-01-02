// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 248: `list.erase(it)` stores nothing in the list, also
// where an element's class owns callables or polymorphic objects.
// expected-no-diagnostics
#include <list>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <functional>
#include <utility>
#include <vector>
#include <weavec.h>
struct View { std::string_view name; int n = 0; };
struct Shape { virtual ~Shape() = default; };
struct Sess { std::unique_ptr<Shape> s; std::function<void()> f; void stop(); bool ended() const; };
struct Con { std::shared_ptr<Sess> s; int n; };
struct Con2 { std::shared_ptr<Sess> s; std::string_view n; };
struct Con3 { std::shared_ptr<Shape> s; std::function<void()> n; };
struct Con4 { std::unique_ptr<Sess> s; };
struct Both { std::string_view name; std::unique_ptr<Shape> s; std::function<void()> f; };
class Server {
  std::list<View> d_; std::map<int, View> m_; std::vector<View> v_; std::list<Both> b_; std::list<View> e_;
  void c(bool all) { for (auto it = d_.begin(); it != d_.end();) { if (!all) { ++it; continue; } it = d_.erase(it); } }
  void d(bool all) { for (auto it = m_.begin(); it != m_.end();) { if (!all) { ++it; continue; } it = m_.erase(it); } }
  void e(bool all) { for (auto it = v_.begin(); it != v_.end();) { if (!all) { ++it; continue; } it = v_.erase(it); } }
  void f(bool all) { for (auto it = b_.begin(); it != b_.end();) { if (!all) { ++it; continue; } it = b_.erase(it); } }
  std::list<Con> h0_; void h0(bool all) { for (auto it = h0_.begin(); it != h0_.end();) { if (!all) { ++it; continue; } it = h0_.erase(it); } }
  std::list<Con2> h1_; void h1(bool all) { for (auto it = h1_.begin(); it != h1_.end();) { if (!all) { ++it; continue; } it = h1_.erase(it); } }
  std::list<Con3> h2_; void h2(bool all) { for (auto it = h2_.begin(); it != h2_.end();) { if (!all) { ++it; continue; } it = h2_.erase(it); } }
  std::list<Con4> h3_; void h3(bool all) { for (auto it = h3_.begin(); it != h3_.end();) { if (!all) { ++it; continue; } it = h3_.erase(it); } }
  void g() { d_.splice(d_.begin(), d_, std::prev(d_.end())); e_.splice(e_.begin(), d_); d_.erase(d_.begin(), d_.end()); }
};
