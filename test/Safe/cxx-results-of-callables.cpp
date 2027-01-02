// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendments 222 and 230: what the result of a callable may point to:
// where the views and the lists of pointers that it captured do, not those.
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
namespace w151 {
struct Message { int id; std::string text; std::optional<int> parent; };
struct Thread { const Message *head; std::vector<Thread> replies; };
struct Store {
  std::map<int, std::unique_ptr<Message>> messages_;
  std::vector<Thread> a1() const {
    std::multimap<int, const Message *> children;
    for (const auto &[id, m] : messages_) children.emplace(m->parent.value_or(0), m.get());
    const std::function<std::vector<Thread>(int)> below = [&](int parent) {
      std::vector<Thread> out;
      for (auto [it, end] = children.equal_range(parent); it != end; ++it) out.push_back({it->second, below(it->second->id)});
      return out;
    };
    return below(0);
  }
  std::vector<Thread> a2() const {
    std::multimap<int, const Message *> children;
    for (const auto &[id, m] : messages_) children.emplace(m->parent.value_or(0), m.get());
    const auto below = [&](const auto &self, int parent) -> std::vector<Thread> {
      std::vector<Thread> out;
      for (auto [it, end] = children.equal_range(parent); it != end; ++it) out.push_back({it->second, self(self, it->second->id)});
      return out;
    };
    return below(below, 0);
  }
  std::vector<const Message *> a3() const {
    std::vector<const Message *> all;
    for (const auto &[id, m] : messages_) all.push_back(m.get());
    const std::function<std::vector<const Message *>(int)> some = [&](int n) {
      std::vector<const Message *> out;
      for (const Message *m : all) if (m->id > n) out.push_back(m);
      return out;
    };
    return some(3);
  }
  std::vector<const Message *> a4() const {
    std::vector<Message> copies;
    for (const auto &[id, m] : messages_) copies.push_back(*m);
    const std::function<std::vector<const Message *>(int)> some = [&](int n) {
      std::vector<const Message *> out;
      for (const Message &m : copies) if (m.id > n) out.push_back(&m);
      return out;
    };
    return some(3); // expected-error {{'some(3)' holds a borrow of 'copies' and is returned [weavec-safe:escape]}}
  }
  const Message *a5() const {
    std::vector<const Message *> all;
    for (const auto &[id, m] : messages_) all.push_back(m.get());
    const std::function<const Message *(int)> some = [&](int n) -> const Message * {
      for (const Message *m : all) if (m->id > n) return m;
      return nullptr;
    };
    return some(3);
  }
};
int f(int a, std::unique_ptr<int> p);
int g(int a, std::unique_ptr<int> &&p);
int b1(std::unique_ptr<int> p) { return f(*p, std::move(p)); }
int b2(std::unique_ptr<int> p) { return g(*p, std::move(p)); }
int b3(std::string s) { auto h = [](std::size_t, std::string) { return 1; }; return h(s.size(), std::move(s)); }
} // namespace w151
namespace w183 {
struct Message { int id; std::string text; };
struct Thread { const Message *head; std::vector<Thread> replies; };
struct Flat { const Message *head; int n; };
struct Store {
  std::map<int, std::unique_ptr<Message>> messages_;
  std::vector<Flat> a1() const { std::vector<const Message *> c; for (const auto &[id, m] : messages_) c.push_back(m.get());
    const std::function<std::vector<Flat>(int)> f = [&](int) { std::vector<Flat> out; for (const Message *m : c) out.push_back({m, 1}); return out; }; return f(0); }
  std::vector<Thread> a2() const { std::vector<const Message *> c; for (const auto &[id, m] : messages_) c.push_back(m.get());
    const std::function<std::vector<Thread>(int)> f = [&](int) { std::vector<Thread> out; for (const Message *m : c) out.push_back({m, {}}); return out; }; return f(0); }
  std::vector<Flat> a3() const { std::multimap<int, const Message *> c; for (const auto &[id, m] : messages_) c.emplace(1, m.get());
    const std::function<std::vector<Flat>(int)> f = [&](int) { std::vector<Flat> out; for (const auto &[k, m] : c) out.push_back({m, 1}); return out; }; return f(0); }
  std::vector<Flat> a4() const { std::multimap<int, const Message *> c; for (const auto &[id, m] : messages_) c.emplace(1, m.get());
    const std::function<std::vector<Flat>(int)> f = [&](int k) { std::vector<Flat> out; for (auto [it, end] = c.equal_range(k); it != end; ++it) out.push_back({it->second, 1}); return out; }; return f(0); }
  std::vector<Thread> a5() const { std::vector<const Message *> c; for (const auto &[id, m] : messages_) c.push_back(m.get());
    const std::function<std::vector<Thread>(int)> f = [&](int k) { std::vector<Thread> out; for (const Message *m : c) if (k > 0) out.push_back({m, f(k - 1)}); return out; }; return f(0); }
  std::vector<Flat> a6() const { std::vector<Message> c; for (const auto &[id, m] : messages_) c.push_back(*m);
    const std::function<std::vector<Flat>(int)> f = [&](int) { std::vector<Flat> out; for (const Message &m : c) out.push_back({&m, 1}); return out; }; return f(0); } // expected-error {{'f(0)' holds a borrow of 'c' and is returned [weavec-safe:escape]}}
  const Message *a7() const { std::vector<const Message *> c; for (const auto &[id, m] : messages_) c.push_back(m.get());
    const std::function<const Message *(int)> f = [&](int i) { return c[static_cast<std::size_t>(i)]; }; return f(0); }
  const Message *a8() const { std::vector<Message> c; for (const auto &[id, m] : messages_) c.push_back(*m);
    const std::function<const Message *(int)> f = [&](int i) { return &c[static_cast<std::size_t>(i)]; }; return f(0); } // expected-error {{what is returned points into 'c', which does not outlive the function [weavec-safe:escape]}}
};
} // namespace w183
namespace w184 {
struct M { int id; std::string text; };
struct V { const M *head; std::vector<V> kids; };
template <class F> auto call(const F &f, int n) { return f(n); }
template <class F> std::string_view callv(const F &f, int n) { return f(n); }
std::vector<V> a1() { std::vector<M> all(3); const auto f = [&](const auto &self, int n) -> std::vector<V> { std::vector<V> out; if (n > 0) out.push_back({&all[0], self(self, n - 1)}); return out; }; return f(f, 1); } // expected-error {{'f(f, 1)' holds a borrow of 'all' and is returned [weavec-safe:escape]}}
std::vector<V> a2(const std::vector<M> &all WEAVEC_LIFETIMEBOUND) { const auto f = [&](const auto &self, int n) -> std::vector<V> { std::vector<V> out; if (n > 0) out.push_back({&all[0], self(self, n - 1)}); return out; }; return f(f, 1); }
std::vector<V> a3() { std::vector<M> all(3); std::vector<const M *> p; for (auto &m : all) p.push_back(&m); const auto f = [&](const auto &self, int n) -> std::vector<V> { std::vector<V> out; if (n > 0) out.push_back({p[0], self(self, n - 1)}); return out; }; return f(f, 1); } // expected-error {{'f(f, 1)' holds a borrow of 'all' and is returned [weavec-safe:escape]}}
std::vector<V> a4(const std::vector<M> &all WEAVEC_LIFETIMEBOUND) { std::vector<const M *> p; for (auto &m : all) p.push_back(&m); const auto f = [&](const auto &self, int n) -> std::vector<V> { std::vector<V> out; if (n > 0) out.push_back({p[0], self(self, n - 1)}); return out; }; return f(f, 1); }
std::string_view b1() { std::string s = "abc"; const auto f = [&](int n) { return std::string_view(s).substr(static_cast<std::size_t>(n)); }; return call(f, 1); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view b2() { std::string s = "abc"; const auto f = [&](int n) { return std::string_view(s).substr(static_cast<std::size_t>(n)); }; return callv(f, 1); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view b3() { std::string s = "abc"; std::string_view v = s; const auto f = [&](int n) { return v.substr(static_cast<std::size_t>(n)); }; return callv(f, 1); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::vector<V> b4() { std::vector<M> all(3); std::vector<const M *> p; for (auto &m : all) p.push_back(&m); std::function<std::vector<V>(int)> f = [&](int n) { std::vector<V> out; if (n > 0) out.push_back({p[0], f(n - 1)}); return out; }; return f(1); } // expected-error {{'f(1)' holds a borrow of 'all' and is returned [weavec-safe:escape]}}
const M *b5() { std::vector<M> all(3); std::vector<const M *> p; for (auto &m : all) p.push_back(&m); std::function<const M *(int)> f = [&](int n) { return p[static_cast<std::size_t>(n)]; }; return f(1); } // expected-error {{what is returned points into 'all', which does not outlive the function [weavec-safe:escape]}}
std::vector<V> b6() { M m{1, "a"}; const M *p = &m; const auto f = [&](const auto &self, int n) -> std::vector<V> { std::vector<V> out; if (n > 0) out.push_back({p, self(self, n - 1)}); return out; }; return f(f, 1); } // expected-error {{'f(f, 1)' holds a borrow of 'm' and is returned [weavec-safe:escape]}}
std::vector<V> b7() { M m{1, "a"}; const M *p = &m; const auto f = [p](const auto &self, int n) -> std::vector<V> { std::vector<V> out; if (n > 0) out.push_back({p, self(self, n - 1)}); return out; }; return f(f, 1); } // expected-error {{'f(f, 1)' holds a borrow of 'm' and is returned [weavec-safe:escape]}}
} // namespace w184
namespace w185 {
template <class F> auto call(const F &f, int n) { return f(n); }
template <class F> std::string_view callv(const F &f) { return f(); }
template <class F> std::string_view callw(F f) { return f(); }
template <class F> std::string_view callx(F &&f) { return std::forward<F>(f)(); }
std::string_view c1() { std::string s = "abc"; return callv([&] { return std::string_view(s); }); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view c2() { std::string s = "abc"; return callw([&] { return std::string_view(s); }); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view c3() { std::string s = "abc"; return callx([&] { return std::string_view(s); }); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view c4() { std::string s = "abc"; auto f = [&] { return std::string_view(s); }; return callv(f); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view c5() { std::string s = "abc"; auto f = [&] { return std::string_view(s); }; return f(); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view c6() { std::string s = "abc"; auto f = [&] { return std::string_view(s); }; std::string_view r = callv(f); return r; } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
int c7() { std::string s = "abc"; auto f = [&] { return std::string_view(s); }; std::string_view r = callv(f); s += "x"; return r[0]; } // expected-error {{'r' points into 's', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
int c8() { std::string s = "abc"; std::string_view r = callv([&] { return std::string_view(s); }); s += "x"; return r[0]; } // expected-error {{'r' points into 's', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
const std::string &c9(const std::vector<std::string> &v) { return call([&](int i) -> const std::string & { return v[0]; }, 1); } // expected-error {{a reference to a temporary 'std::string' is returned, and it does not outlive the function [weavec-safe:escape]}}
int d1() { std::string s = "abc"; std::string_view r = callv([] { return std::string_view("lit"); }); s += "x"; return r[0]; }
std::string_view d2() { std::string s = "abc"; auto f = [s] { return std::string_view(s); }; return callv(f); } // expected-error {{what is returned points into 'f', which does not outlive the function [weavec-safe:escape]}}
} // namespace w185
namespace w186 {
template <class F> std::string_view callv(const F &f) { return f(); }
template <class F> std::string_view callw(F f) { return f(); }
std::string_view plain(const std::function<std::string_view()> &f) { return f(); } // expected-error {{what is returned holds a borrow of 'f', which its type 'std::string_view' does not show [weavec-safe:escape]}}
std::string_view a1() { std::string s = "abc"; std::string_view v = s; return callv([&] { return v; }); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view a2() { std::string s = "abc"; std::string_view v = s; return callw([&] { return v; }); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view a3() { std::string s = "abc"; std::string_view v = s; auto f = [&] { return v; }; return f(); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view a4() { std::string s = "abc"; std::string_view v = s; return callv([v] { return v; }); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view a5() { std::string s = "abc"; std::string_view v = s; std::function<std::string_view()> f = [&] { return v; }; return f(); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view a6() { std::string s = "abc"; std::string_view v = s; return plain([&] { return v; }); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view a7() { std::string s = "abc"; std::vector<std::string_view> v{s}; return callv([&] { return v[0]; }); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view a8(std::string_view s) { std::string_view v = s; return callv([&] { return v; }); }
std::string_view a9(std::string_view s) { std::vector<std::string_view> v{s}; return callv([&] { return v[0]; }); }
std::string_view b1(std::string_view s) { std::string_view v = s; std::function<std::string_view()> f = [&] { return v; }; return f(); }
std::string_view b2(std::string_view s) { return plain([&] { return s; }); }
int b3() { std::string s = "abc"; std::string_view v = s; auto r = callv([&] { return v; }); s += "xyz"; return r[0]; } // expected-error {{'r' points into 's', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
int b4() { std::string s = "abc"; std::string_view v = s; auto r = plain([&] { return v; }); s += "xyz"; return r[0]; } // expected-error {{'r' points into 's', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
std::span<int> b5() { std::vector<int> s(3); std::span<int> v = s; auto f = [&](auto g) { return g(v); }; return f([](std::span<int> x) { return x.subspan(1); }); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
struct Tok { std::string_view text; int line; };
Tok b6() { std::string s = "abc"; std::string_view v = s; auto next = [&] { Tok t{v.substr(0, 1), 1}; v.remove_prefix(1); return t; }; return next(); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
Tok b7(std::string_view v) { auto next = [&] { Tok t{v.substr(0, 1), 1}; v.remove_prefix(1); return t; }; next(); return next(); }
Tok b8() { std::string s = "abc"; Tok k{s, 1}; auto next = [&] { return k; }; return next(); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view c1() { std::string s = "abc"; std::function<std::string_view()> f = [&] { return std::string_view(s); }; return f(); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view c2() { std::vector<std::string> s{"abc"}; std::function<std::string_view(std::size_t)> f = [&](std::size_t i) { return std::string_view(s[i]); }; return f(0); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
struct Num { int a; std::vector<int> more; };
std::span<const int> c3() { Num n{1, {2}}; std::function<std::span<const int>()> f = [&] { return std::span<const int>(n.more); }; return f(); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::span<const int> c4() { Num n{1, {2}}; std::function<std::span<const int>()> f = [&] { return std::span<const int>(&n.a, 1); }; return f(); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::span<const int> c5(std::span<const int> n) { std::function<std::span<const int>()> f = [&] { return n.subspan(1); }; return f(); }
const std::string *c6() { std::vector<std::string> n{"a"}; std::function<const std::string *()> f = [&] { return &n[0]; }; return f(); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
const std::string *c7(const std::vector<std::string> &n) { std::function<const std::string *()> f = [&] { return &n[0]; }; return f(); }
const std::string *c8(const std::vector<std::string> &n) { std::vector<const std::string *> p; for (auto &x : n) p.push_back(&x); std::function<const std::string *()> f = [&] { return p[0]; }; return f(); }
std::string_view c9() { char buf[4] = "abc"; std::function<std::string_view()> f = [&] { return std::string_view(buf, 3); }; return f(); } // expected-error {{what is returned points into 'buf', which does not outlive the function [weavec-safe:escape]}}
std::string_view d1() { std::array<char, 4> buf{"abc"}; std::function<std::string_view()> f = [&] { return std::string_view(buf.data(), 3); }; return f(); } // expected-error {{what is returned points into 'buf', which does not outlive the function [weavec-safe:escape]}}
} // namespace w186
