// RFC 0053 amendment 126: a polymorphic object that a lambda returns holds what
// its body made it from.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
struct Function {
  virtual ~Function() = default;
  virtual int call() const = 0;
};
using P = std::shared_ptr<const Function>;
struct Num : Function {
  int x;
  explicit Num(int x) : x(x) {}
  int call() const override { return x; }
};
struct Ref : Function {
  const int &x;
  explicit Ref(const int &x) : x(x) {}
  int call() const override { return x; }
};
P wrapp(const P &p);
int a1() {
  std::string_view v;
  {
    std::string s = "a";
    v = [&] {
      std::string_view w = s;
      return w;
    }();
  }
  return v[0]; // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int a2() {
  std::string_view v;
  {
    std::string s = "a";
    auto f = [&] {
      std::string_view w = s;
      return w;
    };
    v = f();
  }
  return v[0]; // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int a3() {
  std::string_view v;
  {
    std::string s = "a";
    v = std::invoke([&] {
      std::string_view w = s;
      return w;
    });
  }
  return v[0]; // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int a4() {
  P v;
  {
    int s = 1;
    v = [&] {
      P w = std::make_shared<Ref>(s);
      return w;
    }();
  }
  return v->call(); // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int a5() {
  P v;
  {
    int s = 1;
    auto f = [&] {
      P w = std::make_shared<Ref>(s);
      return w;
    };
    v = f();
  }
  return v->call(); // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int a6() {
  P v;
  {
    int s = 1;
    v = std::invoke([&] {
      P w = std::make_shared<Ref>(s);
      return w;
    });
  }
  return v->call(); // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int a7() {
  P v;
  {
    int s = 1;
    std::function<P()> f = [&] {
      P w = std::make_shared<Ref>(s);
      return w;
    };
    v = f();
  }
  return v->call(); // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int a8() {
  std::vector<P> v;
  {
    int s = 1;
    auto f = [&] {
      std::vector<P> w;
      w.push_back(std::make_shared<Ref>(s));
      return w;
    };
    v = f();
  }
  return v[0]->call(); // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
struct Text : Function {
  std::string_view x;
  explicit Text(std::string_view x) : x(x) {}
  int call() const override { return x[0]; }
};
int a9() {
  P v;
  {
    std::string s = "a";
    v = [&] {
      P w = std::make_shared<Text>(s);
      return w;
    }();
  }
  return v->call(); // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int a10() {
  P v;
  {
    std::string s = "a";
    v = [&] {
      s += "b";
      P w = std::make_shared<Text>(s);
      return w;
    }();
  }
  return v->call(); // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
P good() {
  int n = 0;
  return [&]() -> P {
    ++n;
    return nullptr;
  }();
}
P good2(int n) {
  return [&] {
    P w = std::make_shared<Num>(n);
    return w;
  }();
}
P good3(const std::vector<P> &all) {
  return [&] {
    for (const P &p : all)
      if (p)
        return p;
    return P();
  }();
}
P good4(const std::string &name, const std::vector<P> &all) {
  auto find = [&](std::size_t i) {
    P r;
    if (i < all.size() && !name.empty())
      r = all[i];
    return r;
  };
  return find(name.size());
}
int a11() {
  P v;
  {
    std::string s = "a";
    v = [s] {
      P w = std::make_shared<Text>(s);
      return w;
    }();
  }
  return v->call(); // expected-error {{'v' points into a temporary lambda, which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
int a12() {
  P v;
  {
    std::string s = "a";
    std::string_view t = s;
    v = [t] {
      P w = std::make_shared<Text>(t);
      return w;
    }();
  }
  return v->call(); // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int a13() {
  P v;
  {
    std::string s = "a";
    auto g = [&] {
      P w = std::make_shared<Text>(s);
      return w;
    };
    v = [&] { return g(); }();
  }
  return v->call(); // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
struct H {
  std::string s;
  P get() {
    return [&] { return std::make_shared<Text>(s); }(); // expected-error {{a 'std::shared_ptr<const Text>' is made from one that can still change the object [weavec-safe:thread-share]}} // expected-error {{what is returned holds a borrow of 'this object', which its type 'P' does not show [weavec-safe:escape]}}
  }
  P get2() {
    return [this]() -> P { // expected-error {{what is returned holds a borrow of 's', which its type 'P' does not show [weavec-safe:escape]}}
      P w = std::make_shared<Text>(s);
      return w; // expected-error {{what is returned holds a borrow of 's', which its type 'P' does not show [weavec-safe:escape]}}
    }();
  }
};
int a14() {
  P v;
  {
    std::string s = "a";
    std::function<P(int)> g = [&](int n) -> P {
      if (n)
        return g(n - 1);
      P w = std::make_shared<Text>(s);
      return w;
    };
    v = g(2);
  }
  return v->call(); // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
P good5(const std::string &s) {
  P v;
  {
    std::string_view t = s;
    v = [t] { return std::make_shared<Num>(static_cast<int>(t.size())); }(); // expected-error {{a 'std::shared_ptr<const Num>' is made from one that can still change the object [weavec-safe:thread-share]}}
  }
  return v;
}
int good6(std::string_view s) {
  P v;
  {
    std::string_view t = s;
    v = [t]() -> P { return std::make_shared<Text>(t); }();
  }
  return v->call();
}
int good7(std::string_view s) {
  P v;
  {
    std::string_view t = s;
    v = [&]() -> P { return std::make_shared<Text>(t); }();
  }
  return v->call();
}
int good8() {
  P v;
  {
    P t = std::make_shared<Num>(1);
    v = [&]() -> P { return wrapp(t); }();
  }
  return v->call();
}
int good9() {
  P v;
  {
    P t = std::make_shared<Num>(1);
    v = [t]() -> P { return wrapp(t); }();
  }
  return v->call();
}
int good10() {
  std::vector<P> v;
  {
    std::vector<P> t{std::make_shared<Num>(1)};
    v.push_back([&]() -> P { return wrapp(t[0]); }());
    v.push_back([&] { return t[0]; }());
    v.push_back([&] {
      P q = t[0];
      return q;
    }());
  }
  return v[0]->call();
}
