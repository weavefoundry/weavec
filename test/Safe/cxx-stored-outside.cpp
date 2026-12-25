// RFC 0052 amendment 20: a borrow of the function's own that a lambda stores in
// what it captured, that a call stores in an out parameter, or that is thrown.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <algorithm>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>
thread_local std::string buffer;

int ended1() {
  std::string_view last;
  auto f = [&] {
    std::string s = "a";
    last = s; // expected-error {{a borrow of 's' is stored in 'last', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)last.size();
}

int ended2() {
  const std::string *p = nullptr;
  auto f = [&] {
    std::string s = "a";
    p = &s; // expected-error {{a borrow of 's' is stored in 'p', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)p->size();
}

int ended3() {
  std::vector<std::string_view> p;
  auto f = [&] {
    std::string s = "a";
    p.push_back(s); // expected-error {{a borrow of 's' is stored in 'p', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)p[0].size();
}

int ended4() {
  std::string_view last;
  auto f = [&] { last = buffer; }; // expected-error {{a borrow of 'buffer', which is thread_local, is stored in 'last', which may outlive the thread or see it change [weavec-safe:escape]}}
  f();
  return (int)last.size();
}

int ended5() {
  const std::string *p = nullptr;
  auto f = [&] { p = &buffer; }; // expected-error {{a borrow of 'buffer', which is thread_local, is stored in 'p', which may outlive the thread or see it change [weavec-safe:escape]}}
  f();
  return (int)p->size();
}

int ended6() {
  std::vector<std::string_view> p;
  auto f = [&] { p.push_back(buffer); }; // expected-error {{a borrow of 'buffer', which is thread_local, is stored in 'p', which may outlive the thread or see it change [weavec-safe:escape]}}
  f();
  return (int)p[0].size();
}

int ended7() {
  std::string_view last;
  auto f = [&] {
    std::string s = "a";
    std::string_view t = s;
    last = t; // expected-error {{a borrow of 's' is stored in 'last', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)last.size();
}

int kept1() {
  std::span<const int> s = [] {
    static constexpr int a[] = {1, 2};
    return std::span<const int>(a);
  }();
  return s[0];
}
template <typename T>
void put(T &out, T in) {
  out = in;
}

int ended8() {
  std::string_view v;
  auto f = [&] {
    std::string t = "a";
    auto set = [&](std::string_view s) { v = s; };
    set(t); // expected-error {{a borrow of 't' is stored in 'v', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)v.size();
}

int ended9() {
  std::string_view v;
  auto f = [&] {
    std::string t = "a";
    put<std::string_view>(v, t); // expected-error {{a borrow of 't' is stored in 'v', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)v.size();
}

int ended10() {
  std::string_view v;
  auto f = [&] {
    std::string t = "a";
    std::string_view w = t;
    std::swap(v, w); // expected-error {{a borrow of 't' is stored in 'v', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)v.size();
}

int ended11() {
  std::string_view v;
  auto f = [&] {
    std::string t = "a";
    std::string_view w = t;
    w.swap(v); // expected-error {{a borrow of 't' is stored in 'v', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)v.size();
}

int ended12() {
  std::string_view v;
  {
    std::string t = "a";
    std::string_view w = t;
    std::swap(v, w);
  }
  return (int)v.size(); // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

int ended13() {
  std::string_view v;
  {
    std::string t = "a";
    std::string_view w = t;
    w.swap(v);
  }
  return (int)v.size(); // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

int ended14() {
  std::string_view v;
  {
    std::string t = "a";
    put<std::string_view>(v, t);
  }
  return (int)v.size(); // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

void ended15(std::string_view &v) {
  std::string t = "a";
  put<std::string_view>(v, t); // expected-error {{a borrow of 't' is stored in 'v', which outlives it [weavec-safe:escape]}}
}

void ended16(std::string_view &v) {
  std::string t = "a";
  std::string_view w = t;
  std::swap(v, w); // expected-error {{a borrow of 't' is stored in 'v', which outlives it [weavec-safe:escape]}}
}

void ended17(std::string_view &v) {
  std::string t = "a";
  std::string_view w = t;
  w.swap(v); // expected-error {{a borrow of 't' is stored in 'v', which outlives it [weavec-safe:escape]}}
}

void ended18(std::string_view &v) {
  std::string t = "a";
  std::string_view w = t;
  v.swap(w); // expected-error {{a borrow of 't' is stored in 'v', which outlives it [weavec-safe:escape]}}
}
struct K {
  std::string_view v;
  void ended19() {
    std::string t = "a";
    std::string_view w = t;
    std::swap(v, w); // expected-error {{a borrow of 't' is stored in 'this->v', which outlives it [weavec-safe:escape]}}
  }
};
struct L {
  std::string_view v;
  void ended20() {
    std::string t = "a";
    put<std::string_view>(v, t); // expected-error {{a borrow of 't' is stored in 'this->v', which outlives it [weavec-safe:escape]}}
  }
};

int ended21() {
  try {
    std::string t = "a";
    throw std::string_view(t); // expected-error {{the exception holds a borrow of 't', which may not live where it is caught [weavec-safe:escape]}}
  } catch (std::string_view v) {
    return (int)v.size();
  }
}

int ended22() {
  const std::string *v = nullptr;
  {
    std::string t = "a";
    const std::string *w = &t;
    std::swap(v, w);
  }
  return (int)v->size(); // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

int ended23() {
  std::vector<std::string_view> v;
  {
    std::string t = "a";
    std::vector<std::string_view> w{t};
    std::swap(v, w);
  }
  return (int)v[0].size(); // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

int ended24() {
  std::vector<std::string_view> v;
  {
    std::string t = "a";
    std::vector<std::string_view> w{t};
    w.swap(v);
  }
  return (int)v[0].size(); // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

int ended25() {
  std::string_view v;
  {
    std::string t = "a";
    std::string_view w = t;
    v = std::exchange(w, {});
  }
  return (int)v.size(); // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

int ended26() {
  std::string_view v;
  {
    std::string t = "a";
    std::exchange(v, t);
  }
  return (int)v.size(); // expected-error {{'v' was taken from 't' before the call to 'exchange', which may change what 't' owns [weavec-safe:stale-borrow]}}
}

int ended27() {
  std::vector<std::string_view> v(2);
  {
    std::string t = "a";
    std::fill(v.begin(), v.end(), t);
  }
  return (int)v[0].size(); // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

int ended28() {
  std::vector<std::string_view> v(2);
  auto f = [&] {
    std::string t = "a";
    std::fill(v.begin(), v.end(), t); // expected-error {{a borrow of 't' is stored in 'v.begin()', which outlives it [weavec-safe:escape]}} expected-error {{a borrow of 't' is stored in 'v.end()', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)v[0].size();
}

int ended29() {
  std::vector<std::string_view> v(2);
  auto f = [&] {
    std::string t = "a";
    v[0] = t; // expected-error {{a borrow of 't' is stored in 'v[0]', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)v[0].size();
}

int ended30() {
  std::vector<std::string_view> v(2);
  auto f = [&] {
    std::string t = "a";
    for (auto &e : v)
      e = t; // expected-error {{a borrow of 't' is stored in 'e', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)v[0].size();
}

int ended31() {
  std::vector<std::string_view> v(2);
  {
    std::string t = "a";
    for (auto &e : v)
      e = t;
  }
  return (int)v[0].size(); // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

int ended32() {
  std::string_view v;
  auto f = [&] {
    std::string t = "a";
    auto &r = v;
    r = t; // expected-error {{a borrow of 't' is stored in 'r', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)v.size();
}

int ended33() {
  std::string_view v;
  auto f = [&] {
    std::string t = "a";
    auto *r = &v;
    *r = t; // expected-error {{a borrow of 't' is stored in '*r', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)v.size();
}

int ended34() {
  std::vector<const std::string *> v(2);
  auto f = [&] {
    std::string t = "a";
    v[0] = &t; // expected-error {{a borrow of 't' is stored in 'v[0]', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)v[0]->size();
}

int ended35() {
  const std::string *v[2] = {};
  auto f = [&] {
    std::string t = "a";
    v[0] = &t; // expected-error {{a borrow of 't' is stored in 'v[0]', which outlives it [weavec-safe:escape]}}
  };
  f();
  return (int)v[0]->size();
}

int kept2() {
  std::string a = "a";
  std::string_view v;
  auto f = [&] {
    std::string_view w = a;
    std::swap(v, w);
  };
  f();
  return (int)v.size();
}

int kept3() {
  std::string a = "a";
  std::vector<std::string_view> v;
  auto f = [&] {
    std::vector<std::string_view> w{a};
    v.swap(w);
  };
  f();
  return (int)v.size();
}
struct Own {
  std::string s;
  std::string_view w;
  void get(std::string_view &out) const { out = s; }
  void copy(std::string_view &out) const { out = w; }
};

int ended36() {
  std::string_view v;
  {
    Own o;
    o.get(v);
  }
  return (int)v.size(); // expected-error {{'v' points into 'o', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

int ended37() {
  std::vector<std::string> s{"a"};
  std::vector<std::string_view> v(1);
  std::copy(s.begin(), s.end(), v.begin());
  s.clear();
  return (int)v[0].size(); // expected-error {{'v' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}

int ended38() {
  std::vector<std::string_view> s, v(1);
  {
    std::string t = "a";
    s.push_back(t);
    std::copy(s.begin(), s.end(), v.begin());
  }
  return (int)v[0].size(); // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
struct Oops {
  std::string_view v;
};

void ended39() {
  std::string t = "a";
  throw Oops{t}; // expected-error {{the exception holds a borrow of 't', which may not live where it is caught [weavec-safe:escape]}}
}

void ended40(const std::string &t) {
  throw Oops{t}; // expected-error {{the exception holds a borrow of 't', which may not live where it is caught [weavec-safe:escape]}}
}

int kept4() {
  std::vector<std::string_view> v(1);
  {
    std::vector<std::string_view> s{"a"};
    std::copy(s.begin(), s.end(), v.begin());
  }
  return (int)v[0].size();
}

void kept5(int n) {
  if (n)
    throw Oops{"literal"};
  throw std::string("a");
}

void kept6(std::string_view &out, const std::string &) {
  std::string_view w = "a";
  std::swap(out, w);
}
struct M {
  std::vector<std::string_view> v;
  void kept7(std::string_view a) {
    std::vector<std::string_view> w{a};
    std::swap(v, w);
    v.swap(w);
  }
};
struct N {
  std::string_view v;
  std::string_view kept8(std::string_view a) { return std::exchange(v, a); }
};
struct P {
  std::vector<int> v;
  void kept9() {
    std::vector<int> w{1};
    std::swap(v, w);
    v.swap(w);
    std::fill(v.begin(), v.end(), 0);
  }
};
struct Q {
  std::string_view v = std::string("a"); // expected-error {{'v' would keep a borrow of a temporary 'std::string', which ends before it [weavec-safe:escape]}}
  int ended41 = 0;
};
struct R {
  std::string s;
  std::string_view v = "a";
  int *p = nullptr;
  std::string kept10 = std::string("b") + "c";
};
struct Mu {
  mutable std::string_view v;
  void ended42(const Mu &m, const std::string &WEAVEC_ESCAPES s);
  void f() {
    Mu m;
    {
      std::string t = "a";
      ended42(m, t);
    }
    use(m); // expected-error {{'m' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
  }
  static void use(const Mu &);
};
