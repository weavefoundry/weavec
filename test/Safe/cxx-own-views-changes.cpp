// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note -w -ferror-limit=0 %s
//
// RFC 0053 amendment 84: a view into the object's own part is refused where a
// copy of the object, a function of its class, or code that is given a way in
// could leave it pointing at what is gone.
#include <algorithm>
#include <any>
#include <deque>
#include <functional>
#include <istream>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

class no1 {
public:
  no1() = default;
  no1(const no1 &) = delete;
  no1 &operator=(const no1 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() { d.clear(); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no2 {
public:
  no2() = default;
  no2(const no2 &) = delete;
  no2 &operator=(const no2 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() { d.pop_back(); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no3 {
public:
  no3() = default;
  no3(const no3 &) = delete;
  no3 &operator=(const no3 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() { d[0] += "x"; }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no4 {
public:
  no4() = default;
  no4(const no4 &) = delete;
  no4 &operator=(const no4 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  std::string &c() { return d[0]; }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no5 {
public:
  no5() = default;
  no5(const no5 &) = delete;
  no5 &operator=(const no5 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  std::deque<std::string> &c() { return d; }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no9 {
public:
  no9() = default;
  no9(const no9 &) = delete;
  no9 &operator=(const no9 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  const std::vector<std::string_view> &c() const { return m; }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no10 {
public:
  no10() = default;
  no10(const no10 &) = delete;
  no10 &operator=(const no10 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c(std::string_view &o) const { o = m[0]; }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no11 {
public:
  no11() = default;
  no11(const no11 &) = delete;
  no11 &operator=(const no11 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c(std::vector<std::string_view> &o) const { o.push_back(m[0]); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no12 {
public:
  no12() = default;
  no12(const no12 &) = delete;
  no12 &operator=(const no12 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c(no12 &o) const { o.m = m; }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no13 {
public:
  no13() = default;
  no13(const no13 &) = delete;
  no13 &operator=(const no13 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c(no13 &o) const { o.d.clear(); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no14 {
public:
  no14() = default;
  no14(const no14 &) = delete;
  no14 &operator=(const no14 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  std::deque<std::string> c() { return std::move(d); } // expected-error {{'d' is left moved when the function returns [weavec-safe:owner-moved]}}

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no15 {
public:
  no15() = default;
  no15(const no15 &) = delete;
  no15 &operator=(const no15 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c(std::deque<std::string> &o) { o.swap(d); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no16 {
public:
  no16() = default;
  no16(const no16 &) = delete;
  no16 &operator=(const no16 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c(std::deque<std::string> &o) { std::swap(o, d); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};
void grow(std::deque<std::string> &);

class no17 {
public:
  no17() = default;
  no17(const no17 &) = delete;
  no17 &operator=(const no17 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() { grow(d); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no18 {
public:
  no18() = default;
  no18(const no18 &) = delete;
  no18 &operator=(const no18 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c();

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no19 {
public:
  no19() = default;
  no19(const no19 &) = delete;
  no19 &operator=(const no19 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  template <class F> void c(F f) { f(d); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no20 {
public:
  no20() = default;
  no20(const no20 &) = delete;
  no20 &operator=(const no20 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  friend void ff(no20 &o);

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no21 {
public:
  no21() = default;
  no21(const no21 &) = delete;
  no21 &operator=(const no21 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    auto l = [this] { d.clear(); };
    l();
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no22 {
public:
  no22() = default;
  no22(const no22 &) = delete;
  no22 &operator=(const no22 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c(const std::function<void(std::string &)> &f) {
    for (auto &s : d)
      f(s);
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no23 {
public:
  no23() = default;
  no23(const no23 &) = delete;
  no23 &operator=(const no23 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  std::function<std::size_t()> c() {
    return [v = m[0]] { return v.size(); }; // expected-error {{the callable that is returned captures 'm' by reference, and its type does not show it [weavec-safe:escape]}}
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no26 {
public:
  no26() = default;
  no26(const no26 &) = delete;
  no26 &operator=(const no26 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    std::string *p = &d[0];
    p->clear();
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no27 {
public:
  no27() = default;
  no27(const no27 &) = delete;
  no27 &operator=(const no27 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  auto c() { return d.begin(); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no28 {
public:
  no28() = default;
  no28(const no28 &) = delete;
  no28 &operator=(const no28 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() { d.insert(d.begin(), "x"); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no29 {
public:
  no29() = default;
  no29(const no29 &) = delete;
  no29 &operator=(const no29 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }

private:
  std::vector<std::string> d;
  std::vector<std::string_view> m;
};

class no30 {
public:
  no30() = default;
  no30(const no30 &) = delete;
  no30 &operator=(const no30 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }

public:
  std::deque<std::string> d;

private:
  std::vector<std::string_view> m;
};

class no31 {
public:
  no31() = default;
  no31(const no31 &) = delete;
  no31 &operator=(const no31 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }

private:
  std::deque<std::string> d;

public:
  std::vector<std::string_view> m;
};

class no32 {
public:
  no32() = default;
  no32(const no32 &) = delete;
  no32 &operator=(const no32 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    m.clear();
    add("x");
    d.clear();
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no33 {
public:
  no33() = default;
  no33(const no33 &) = delete;
  no33 &operator=(const no33 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c(bool b) {
    if (b)
      m.clear();
    d.clear();
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no34 {
public:
  no34() = default;
  no34(const no34 &) = delete;
  no34 &operator=(const no34 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    m = {d[0]}; // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
    d.clear();
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no35 {
public:
  no35() = default;
  no35(const no35 &) = delete;
  no35 &operator=(const no35 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    m.clear();
    m.push_back(d[0]); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
    d.clear();
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no36 {
public:
  no36() = default;
  no36(const no36 &) = delete;
  no36 &operator=(const no36 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  struct In {
    void c(no36 &o) { o.d.clear(); }
  };

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no37 {
public:
  no37() = default;
  no37(const no37 &) = delete;
  no37 &operator=(const no37 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() { std::erase(d, "x"); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no38 {
public:
  no38() = default;
  no38(const no38 &) = delete;
  no38 &operator=(const no38 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() { std::sort(d.begin(), d.end()); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no39 {
public:
  no39() = default;
  no39(const no39 &) = delete;
  no39 &operator=(const no39 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    auto f = &no39::d;
    (this->*f).clear();
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no40 {
public:
  no40() = default;
  no40(const no40 &) = default;
  void add() {
    d.emplace_back("s");
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no41 {
public:
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};
no41 copy(const no41 &o) { return o; }

class no42 {
public:
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

struct Out {
  std::string_view v;
  void set(std::string_view s) { v = s; }
};

class no43 {
public:
  no43() = default;
  no43(const no43 &) = delete;
  no43 &operator=(const no43 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c(Out &o) const { o.set(m[0]); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no45 {
public:
  no45() = default;
  no45(const no45 &) = delete;
  no45 &operator=(const no45 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    for (auto &s : d)
      s.clear();
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no46 {
public:
  no46() = default;
  no46(const no46 &) = delete;
  no46 &operator=(const no46 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    std::ranges::for_each(d, [](std::string &s) { s.clear(); });
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no47 {
public:
  no47() = default;
  no47(const no47 &) = delete;
  no47 &operator=(const no47 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }

private:
  void h(std::string &s) { s.clear(); }

public:
  void c() { h(d[0]); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no48 {
public:
  no48() = default;
  no48(const no48 &) = delete;
  no48 &operator=(const no48 &) = delete;
  void add(std::string s) {
    d.push_back(std::move(s));
    p.push_back(&d.back());
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() { p[0]->clear(); } // expected-error {{'this->p[0]' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}

private:
  std::deque<std::string> d;
  std::vector<std::string *> p;
  std::vector<std::string_view> m;
};

class no49 {
public:
  no49() = default;
  no49(const no49 &) = delete;
  no49 &operator=(const no49 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m[d.back()] = 1; // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() { d.pop_front(); }

private:
  std::deque<std::string> d;
  std::map<std::string_view, int> m;
};

class no50 {
public:
  no50() = default;
  no50(const no50 &) = delete;
  no50 &operator=(const no50 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  std::string *c() { return d.empty() ? nullptr : &d[0]; }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no52 {
public:
  no52() = default;
  no52(const no52 &) = delete;
  no52 &operator=(const no52 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() { *this->d.begin() = "x"; }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no53 {
public:
  no53() = default;
  no53(const no53 &) = delete;
  no53 &operator=(const no53 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() { std::deque<std::string> o = std::move(d); } // expected-error {{'d' is left moved when the function returns [weavec-safe:owner-moved]}}

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no57 {
public:
  no57() = default;
  no57(const no57 &) = delete;
  no57 &operator=(const no57 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  const std::string_view *c() const { return m.data(); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no58 {
public:
  no58() = default;
  no58(const no58 &) = delete;
  no58 &operator=(const no58 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  auto c() const { return m.begin(); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no59 {
public:
  no59() = default;
  no59(const no59 &) = delete;
  no59 &operator=(const no59 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  ~no59() { d.clear(); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no60 {
public:
  no60() = default;
  no60(const no60 &) = delete;
  no60 &operator=(const no60 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    auto &r = d;
    r.clear();
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no61 {
public:
  no61() = default;
  no61(const no61 &) = delete;
  no61 &operator=(const no61 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    auto [a, b] = std::tie(d, m); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
    a.clear();
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no62 {
public:
  no62() = default;
  no62(const no62 &) = delete;
  no62 &operator=(const no62 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    decltype(auto) s = d.front();
    s = "x";
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no63 {
public:
  no63() = default;
  no63(const no63 &) = delete;
  no63 &operator=(const no63 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    auto l = [this](std::string &s) { s.clear(); };
    l(d[0]);
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no64 {
public:
  no64() = default;
  no64(const no64 &) = delete;
  no64 &operator=(const no64 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void h(std::string *s) { s->clear(); }
  void c() { h(&d[0]); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no65 {
public:
  no65() = default;
  no65(const no65 &) = delete;
  no65 &operator=(const no65 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  static void h(std::string &s) { s.clear(); }
  void c() { h(d[0]); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no66 {
public:
  no66() = default;
  no66(const no66 &) = delete;
  no66 &operator=(const no66 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void operator()(std::string &s) { s.clear(); }
  void c() { (*this)(d[0]); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no67 {
public:
  no67() = default;
  no67(const no67 &) = delete;
  no67 &operator=(const no67 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  template <class F> void each(F f) {
    for (auto &s : d)
      f(static_cast<int>(s.size()));
  }
  template <class F> void once(F f) { f(1); }
  // (`once` does not look at `d`.)
  void ok() {
    once([this](int) { d.push_back("x"); });
  }
  void c() {
    each([this](int) { d.clear(); }); // expected-error {{the lambda may change 'd', which is passed with it [weavec-safe:call-alias]}}
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no68 {
public:
  no68() = default;
  no68(const no68 &) = delete;
  no68 &operator=(const no68 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    std::vector<std::string *> o;
    for (auto &s : d)
      o.push_back(&s);
    for (auto *s : o)
      s->clear();
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no69 {
public:
  no69() = default;
  no69(const no69 &) = delete;
  no69 &operator=(const no69 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    auto &[x, y] = *this;
    x.clear();
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no70 {
public:
  no70() = default;
  no70(const no70 &) = delete;
  no70 &operator=(const no70 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    std::visit([this](auto) { d.clear(); }, v);
  }

private:
  std::variant<int, char> v;

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no71 {
public:
  no71() = default;
  no71(const no71 &) = delete;
  no71 &operator=(const no71 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    for (auto it = d.begin(); it != d.end();)
      it = d.erase(it);
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no72 {
public:
  no72() = default;
  no72(const no72 &) = delete;
  no72 &operator=(const no72 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() { std::swap(d.front(), d.back()); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no73 {
public:
  no73() = default;
  no73(const no73 &) = delete;
  no73 &operator=(const no73 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() { d.front().swap(d.back()); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no74 {
public:
  no74() = default;
  no74(const no74 &) = delete;
  no74 &operator=(const no74 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    std::string s = std::move(d.front());
    d.pop_front();
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no75 {
public:
  no75() = default;
  no75(const no75 &) = delete;
  no75 &operator=(const no75 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() { d.resize(1); }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no76 {
public:
  no76() = default;
  no76(const no76 &) = delete;
  no76 &operator=(const no76 &) = delete;
  void add(std::string_view s) {
    d.emplace_back(s);
    m.push_back(d.back()); // expected-error {{'this->m' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  void c() {
    std::unique_ptr<std::string> u;
    std::string &r = u ? *u : d[0];
    r = "x";
  }

private:
  std::deque<std::string> d;
  std::vector<std::string_view> m;
};

class no101 {
public:
  no101() = default;
  no101(const no101 &) = delete;
  no101 &operator=(const no101 &) = delete;
  void add() {
    d.emplace_back("s");
    it = d.cbegin(); // expected-error {{'this->it' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }

private:
  std::deque<std::string> d;
  std::deque<std::string>::const_iterator it;
};

class no102 {
public:
  no102() = default;
  no102(const no102 &) = delete;
  no102 &operator=(const no102 &) = delete;
  void add() {
    d.emplace_back("s");
    it = d.cbegin(); // expected-error {{'this->it' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }

private:
  std::deque<std::string> d;
  std::optional<std::deque<std::string>::const_iterator> it;
};

class no103 {
public:
  no103() = default;
  no103(const no103 &) = delete;
  no103 &operator=(const no103 &) = delete;
  void add() {
    d.emplace_back("s");
    it.push_back(d.cbegin()); // expected-error {{'this->it' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }

private:
  std::deque<std::string> d;
  std::vector<std::deque<std::string>::const_iterator> it;
};

class no107 {
public:
  no107() = default;
  no107(const no107 &) = delete;
  no107 &operator=(const no107 &) = delete;
  void add() {
    d.emplace_back("s");
    it = std::span<std::string>(d); // expected-error {{'this->it' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }

private:
  std::vector<std::string> d;
  std::span<std::string> it;
};

class no108 {
public:
  explicit no108(std::string_view t) : d(t), v(t) {}
  no108(const no108 &) = delete;
  no108 &operator=(const no108 &) = delete;
  void f() {
    v = d; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
    d = "y";
  }

private:
  std::string d;
  std::string_view v;
};

class no109 {
public:
  explicit no109() : v(d), d("long enough to be on the heap, I hope") {} // expected-error {{field 'd' is uninitialized when used here}} // expected-error {{'v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  no109(const no109 &) = delete;
  no109 &operator=(const no109 &) = delete;

private:
  std::string_view v;
  std::string d;
};

class no110 {
public:
  no110() {
    v = d; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
    d = "x";
  }
  no110(const no110 &) = delete;
  no110 &operator=(const no110 &) = delete;

private:
  std::string_view v;
  std::string d;
};

class no112 {
public:
  explicit no112(const no112 *o) {
    d = "x";
    v = d; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
    if (o)
      v = o->v;
  }
  no112(const no112 &) = delete;
  no112 &operator=(const no112 &) = delete;

private:
  std::string_view v;
  std::string d;
};

class no113 {
public:
  no113() : no113(1) { d = "z"; }
  explicit no113(int) {
    d = "x";
    v = d; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  no113(const no113 &) = delete;
  no113 &operator=(const no113 &) = delete;

private:
  std::string_view v;
  std::string d;
};

struct B {
  std::string d;
  void set() { d = "x"; }
};

class no114 : private B {
public:
  no114(const no114 &) = delete;
  no114 &operator=(const no114 &) = delete;
  no114() { v = d; } // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}

private:
  std::string_view v;
};

class no115 {
public:
  no115() {
    b.set();
    v = b.d; // expected-error {{'this->v' would point into 'b', a part of the same object [weavec-safe:escape]}}
  }
  no115(const no115 &) = delete;
  no115 &operator=(const no115 &) = delete;
  void f() { b.set(); }

private:
  B b;
  std::string_view v;
};

class no117 {
public:
  no117() {
    b.set();
    v = b.d; // expected-error {{'this->v' would point into 'b', a part of the same object [weavec-safe:escape]}}
  }
  no117(const no117 &) = delete;
  no117 &operator=(const no117 &) = delete;
  B &g() { return b; }

private:
  B b;
  std::string_view v;
};

class no118 {
public:
  no118() {
    d = "x";
    v = d; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  no118(const no118 &) = delete;
  no118 &operator=(const no118 &) = delete;
  auto g() { return std::ranges::ref_view(d); }

private:
  std::string d;
  std::string_view v;
};

class no119 {
public:
  no119() {
    d = "x";
    v = d; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  no119(const no119 &) = delete;
  no119 &operator=(const no119 &) = delete;
  std::span<char> g() { return d; }

private:
  std::string d;
  std::string_view v;
};

class no120 {
public:
  no120() {
    d = "x";
    v = d; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  no120(const no120 &) = delete;
  no120 &operator=(const no120 &) = delete;
  std::pair<int, std::string *> g() { return {1, &d}; } // expected-error {{'this' is kept by 'pair', and 'g' only borrows it [weavec-safe:escape]}}

private:
  std::string d;
  std::string_view v;
};

class no121 {
public:
  no121() {
    d = "x";
    v = d; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  no121(const no121 &) = delete;
  no121 &operator=(const no121 &) = delete;
  std::vector<std::string *> g() {
    std::vector<std::string *> o;
    o.push_back(&d); // (The caller sees what the result holds.)
    return o;
  }

private:
  std::string d;
  std::string_view v;
};

class no122 {
public:
  no122() {
    d = "x";
    v = d; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  no122(const no122 &) = delete;
  no122 &operator=(const no122 &) = delete;
  void g(std::vector<std::string *> &o) { o.push_back(&d); } // expected-error {{'this' is kept by 'push_back', and 'g' only borrows it [weavec-safe:escape]}}

private:
  std::string d;
  std::string_view v;
};

class no123 {
public:
  no123() {
    d = "x";
    v = d; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  no123(const no123 &) = delete;
  no123 &operator=(const no123 &) = delete;
  void g(std::string *&o) { o = &d; } // expected-error {{'this' is kept by 'o', and 'g' only borrows it [weavec-safe:escape]}}

private:
  std::string d;
  std::string_view v;
};

struct Q {
  std::string *q;
};

class no124 {
public:
  no124() {
    d = "x";
    v = d; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  no124(const no124 &) = delete;
  no124 &operator=(const no124 &) = delete;
  void g(Q &o) { o.q = &d; } // expected-error {{'this' is kept by 'o.q', and 'g' only borrows it [weavec-safe:escape]}}

private:
  std::string d;
  std::string_view v;
};

class no125 {
public:
  no125() {
    d = "x";
    v = d; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  no125(const no125 &) = delete;
  no125 &operator=(const no125 &) = delete;
  char &g() { return d[0]; }

private:
  std::string d;
  std::string_view v;
};

class no126 {
public:
  no126() {
    d = "x";
    v = d; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  no126(const no126 &) = delete;
  no126 &operator=(const no126 &) = delete;
  void g(std::string s) { std::exchange(d, s); }

private:
  std::string d;
  std::string_view v;
};

class no127 {
public:
  no127() {
    d = "x";
    v = d; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  }
  no127(const no127 &) = delete;
  no127 &operator=(const no127 &) = delete;
  void g(std::istream &i);

private:
  std::string d;
  std::string_view v;
};

class no128 {
public:
  no128() = default;
  no128(const no128 &) = delete;
  no128 &operator=(const no128 &) = delete;
  void set() { v = d; } // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  void f() {
    v = {};
    set();
    d = "x";
  }

private:
  std::string d;
  std::string_view v;
};

class no129 {
public:
  no129() = default;
  no129(const no129 &) = delete;
  no129 &operator=(const no129 &) = delete;
  void set() { v = d; } // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  void f() {
    auto &r = v;
    v = {};
    r = d; // expected-error {{'r' would point into 'd', a part of the same object [weavec-safe:escape]}}
    d = "x";
  }

private:
  std::string d;
  std::string_view v;
};

class no130 {
public:
  no130() = default;
  no130(const no130 &) = delete;
  no130 &operator=(const no130 &) = delete;
  void set() { v = d; } // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  void f() {
    auto l = [&] { v = d; }; // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
    v = {};
    l();
    d = "x";
  }

private:
  std::string d;
  std::string_view v;
};

class no131 {
public:
  no131() = default;
  no131(const no131 &) = delete;
  no131 &operator=(const no131 &) = delete;
  static void h(no131 &o) { o.set(); }
  void set() { v = d; } // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  void f() {
    v = {};
    h(*this);
    d = "x";
  }

private:
  std::string d;
  std::string_view v;
};

class no132 {
public:
  no132() = default;
  no132(const no132 &) = delete;
  no132 &operator=(const no132 &) = delete;
  void set() { p[0] = d.data(); } // expected-error {{'this' is kept by 'p[0]', and 'set' only borrows it [weavec-safe:escape]}}
  void f() {
    p[0] = nullptr;
    p[1] = d.data(); // expected-error {{'this' is kept by 'p[1]', and 'f' only borrows it [weavec-safe:escape]}}
    d = "x";
  }

private:
  std::string d;
  const char *p[2];
  std::string_view v;
  void s2() { v = d; } // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
};

class no133 {
public:
  no133() = default;
  no133(const no133 &) = delete;
  no133 &operator=(const no133 &) = delete;
  void set() { v.push_back(d); } // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  void f() {
    v.clear();
    v.resize(3);
    v[1] = d; // expected-error {{'this->v[1]' would point into 'd', a part of the same object [weavec-safe:escape]}}
    d = "x";
  }

private:
  std::string d;
  std::vector<std::string_view> v;
};

class no134 {
public:
  no134() = default;
  no134(const no134 &) = delete;
  no134 &operator=(const no134 &) = delete;
  void set() { v.push_back(d); } // expected-error {{'this->v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  void f() {
    v.clear();
    fill(v, d);
    d = "x";
  }
  static void fill(std::vector<std::string_view> &o, const std::string &s) {
    o.push_back(s); // expected-error {{'o' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
  }

private:
  std::string d;
  std::vector<std::string_view> v;
};

class no57a {
  std::string_view v = d; // expected-error {{'v' would point into 'd', a part of the same object [weavec-safe:escape]}}
  std::string d = "x";

public:
  no57a() = default;
  no57a(const no57a &) = delete;
  no57a &operator=(const no57a &) = delete;
};

class no57b {
  std::string d = "x";
  std::string_view v = d; // expected-error {{'v' would point into 'd', a part of the same object [weavec-safe:escape]}}

public:
  std::string_view g() const { return v; }
};
no57b twice() {
  no57b a;
  no57b b = a;
  return b;
}
