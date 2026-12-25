// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note -w -ferror-limit=0 %s
//
// RFC 0053 amendment 84: a view that an object keeps of its own part, given
// out by a function of its class, is a borrow of the object for the caller.
#include <algorithm>
#include <any>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

struct Tok {
  int k;
  std::string_view t;
};

class Names {
public:
  Names() = default;
  Names(const Names &) = delete;
  Names &operator=(const Names &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back());
  }
  void clear() {
    m.clear();
    d.clear();
  }
  std::string_view one() const { return m[0]; }
  std::vector<std::string_view> all() const { return m; }
  std::vector<std::string_view> some() const {
    std::vector<std::string_view> o;
    for (auto v : m)
      o.push_back(v);
    return o;
  }
  std::optional<std::string_view> maybe() const {
    if (m.empty())
      return std::nullopt;
    return m.back();
  }
  Tok tok() const { return {1, m[0]}; }
  std::pair<std::string_view, int> pr() const { return {m[0], 1}; }
  auto lam() const {
    return [v = m[0]] { return v.size(); };
  }
  const std::string *ptr() const { return p[0]; }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
  std::vector<const std::string *> p;
};
std::size_t use(std::string_view);
std::string_view no1() {
  Names i;
  i.add("x");
  return i.one(); // expected-error {{what is returned points into 'i', which does not outlive the function [weavec-safe:escape]}}
}
std::vector<std::string_view> no2() {
  Names i;
  i.add("x");
  return i.all(); // expected-error {{what is returned points into 'i', which does not outlive the function [weavec-safe:escape]}}
}
std::vector<std::string_view> no3() {
  Names i;
  i.add("x");
  return i.some(); // expected-error {{what is returned points into 'i', which does not outlive the function [weavec-safe:escape]}}
}
std::optional<std::string_view> no4() {
  Names i;
  i.add("x");
  return i.maybe(); // expected-error {{what is returned points into 'i', which does not outlive the function [weavec-safe:escape]}}
}
Tok no5() {
  Names i;
  i.add("x");
  return i.tok(); // expected-error {{what is returned points into 'i', which does not outlive the function [weavec-safe:escape]}}
}
auto no6() {
  Names i;
  i.add("x");
  return i.pr(); // expected-error {{what is returned points into 'i', which does not outlive the function [weavec-safe:escape]}}
}
std::size_t no7() {
  Names i;
  i.add("x");
  const auto v = i.one();
  i.clear();
  return use(v); // expected-error {{'v' points into 'i.m', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t no8() {
  Names i;
  i.add("x");
  const auto v = i.all();
  i.clear();
  return use(v[0]); // expected-error {{'v' points into 'i.m', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t no9() {
  Names i;
  i.add("x");
  const auto v = i.some();
  i.clear();
  return use(v[0]); // expected-error {{'v' points into 'i.m', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t no10() {
  Names i;
  i.add("x");
  const auto v = i.tok();
  i.clear();
  return use(v.t); // expected-error {{'v' points into 'i.m', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t no11() {
  Names i;
  i.add("x");
  const auto v = i.maybe();
  i.clear();
  return use(*v); // expected-error {{'v' points into 'i.m', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t no12() {
  std::string_view v;
  {
    Names i;
    i.add("x");
    v = i.one();
  }
  return use(v); // expected-error {{'v' points into 'i', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t no13() {
  std::vector<std::string_view> v;
  {
    Names i;
    i.add("x");
    v.push_back(i.one());
  }
  return use(v[0]); // expected-error {{'v' points into 'i', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t no14() {
  Names i;
  i.add("x");
  const auto [v, n] = i.pr();
  i.clear();
  return use(v); // expected-error {{'[v, n]' points into 'i.m', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
const std::string *no15() {
  Names i;
  return i.ptr(); // expected-error {{what is returned points into 'i', which does not outlive the function [weavec-safe:escape]}}
}

struct Outer {
  Names i;
  std::string_view s() const { return i.one(); }
  void clear() { i.clear(); }
};
std::string_view no16() {
  Outer o;
  return o.s(); // expected-error {{what is returned points into 'o.i', which does not outlive the function [weavec-safe:escape]}}
}
std::size_t no17() {
  Outer o;
  auto v = o.s();
  o.clear();
  return use(v); // expected-error {{'v' points into 'o.i', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t ok1() {
  Names i;
  i.add("x");
  const auto v = i.one();
  const auto n = use(v);
  i.clear();
  return n + use(i.one());
}
std::size_t no18() {
  Names i;
  i.add("x");
  auto &r = i;
  const auto v = r.one();
  i.clear();
  return use(v); // expected-error {{'v' points into 'i.m', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}

class Lexer {
public:
  explicit Lexer(std::string source)
      : source_(std::move(source)), rest_(source_) {}
  Lexer(const Lexer &) = delete;
  Lexer &operator=(const Lexer &) = delete;
  std::optional<Tok> next() {
    if (rest_.empty())
      return std::nullopt;
    const auto n = std::min(rest_.find(' '), rest_.size());
    Tok t{1, rest_.substr(0, n)};
    rest_.remove_prefix(n);
    return t;
  }
  std::string_view peek() const { return rest_; }

private:
  std::string source_;
  std::string_view rest_;
};
std::size_t ok2() {
  Lexer l("a b");
  std::size_t n = 0;
  while (auto t = l.next())
    n += t->t.size();
  return n;
}
std::optional<Tok> no19() {
  Lexer l("a b");
  return l.next(); // expected-error {{what is returned points into 'l', which does not outlive the function [weavec-safe:escape]}}
}
auto no20() {
  Names i;
  i.add("x");
  return i.lam(); // expected-error {{what is returned points into 'i', which does not outlive the function [weavec-safe:escape]}}
}
