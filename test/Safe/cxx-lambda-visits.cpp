// RFC 0053 amendment 126: a visitor that returns what a member function makes,
// and what a lambda gives a member function of the object it captured.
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
struct Whole : Function {
  int x;
  explicit Whole(int x) : x(x) {}
  int call() const override { return x; }
};
struct Ref : Function {
  const int &x;
  explicit Ref(const int &x) : x(x) {}
  int call() const override { return x; }
};
struct Number {
  double v;
};
struct Value {
  std::variant<double, P> data;
};
struct Call {
  std::string name;
  std::vector<double> args;
};
struct Lit {
  Value v;
};
struct Expr {
  std::variant<Number, Call> node;
  int at = 0;
};
struct Expr2 {
  std::variant<Number, Lit> node;
  int at = 0;
};
class In {
public:
  Value eval(const Number &n, int at);
  Value eval(const Call &n, int at);
  Value eval(const Lit &n, int at);
  Value run(const Expr &e) {
    return std::visit([&](const auto &node) { return eval(node, e.at); },
                      e.node);
  }
  Value run2(const Expr2 &e) {
    return std::visit([&](const auto &node) { return eval(node, e.at); },
                      e.node);
  }
  Value run3(const Expr &e) {
    return std::visit(
        [&](const auto &node) -> Value { return eval(node, e.at); }, e.node);
  }
  Value run4(const Expr &e) {
    return std::visit(
        [this, at = e.at](const auto &node) { return eval(node, at); }, e.node);
  }
  Value run5(const Expr &e) {
    const int at = e.at;
    return std::visit([&](const auto &node) { return eval(node, at); }, e.node);
  }
  Value run6(const Expr &e) {
    return [&] { return eval(std::get<Number>(e.node), e.at); }();
  }
};
struct Out {
  std::vector<Value> kept;
  Value eval(const Lit &n, int at);
  Value look(const Lit &n, int at) const;
  Value a(const Lit &e) { return eval(e, 1); }
  Value b(const Expr2 &e) { return eval(std::get<Lit>(e.node), 1); }
  Value c(const Lit &e) {
    return [&] { return eval(e, 1); }();
  }
  Value d(const Lit &e) const {
    return [&] { return look(e, 1); }();
  }
  Value f(const Expr2 &e) const {
    return std::visit(
        [&](const auto &n) {
          if constexpr (requires { n.v.data; })
            return look(n, 1);
          else
            return Value();
        },
        e.node);
  }
};
struct Named2 : Function {
  const std::string &x;
  explicit Named2(const std::string &x) : x(x) {}
  int call() const override { return x[0]; }
};
Value wrap(const P &p);
Value copy(const Lit &l);
double number(double);
Value bad1() {
  Value v;
  {
    int x = 1;
    v = [&] { return Value{P(std::make_shared<Ref>(x))}; }();
  }
  return v; // expected-error {{'v' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{'v' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
}
Value bad2() {
  Value v;
  {
    int x = 1;
    P p = std::make_shared<Ref>(x);
    v = [&] { return wrap(p); }();
  }
  return v; // expected-error {{'v' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{'v' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
}
Value bad3() {
  Value v;
  {
    int x = 1;
    v = [&] {
      P p = std::make_shared<Ref>(x);
      return wrap(p);
    }();
  }
  return v; // expected-error {{'v' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{'v' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
}
Value bad4() {
  Value v;
  {
    int x = 1;
    v = [](P p) { return wrap(p); }(std::make_shared<Ref>(x));
  }
  return v; // expected-error {{'v' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{'v' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
}
Value bad5() {
  Value v;
  {
    int x = 1;
    Lit l{{P(std::make_shared<Ref>(x))}};
    v = [&] { return copy(l); }();
  }
  return v; // expected-error {{'v' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{'v' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
}
Value bad6() {
  Value v;
  {
    int x = 1;
    Expr2 l{Lit{{P(std::make_shared<Ref>(x))}}};
    v = std::visit(
        [&](const auto &n) {
          if constexpr (requires { n.v.data; })
            return copy(n);
          else
            return Value();
        },
        l.node);
  }
  return v; // expected-error {{'v' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{'v' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
}
Value bad7() {
  Value v;
  {
    int x = 1;
    P p = std::make_shared<Ref>(x);
    v = [p] { return wrap(p); }();
  }
  return v; // expected-error {{'v' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{'v' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
}
Value bad8(const Expr &e) {
  return std::visit(
      [&](const auto &n) {
        if constexpr (requires { n.name; })
          return Value{P(std::make_shared<Named2>(n.name))}; // expected-error {{what is returned holds a borrow of 'n.name', which its type 'Value' does not show [weavec-safe:escape]}}
        else
          return Value();
      },
      e.node);
}
Value good1(const Expr &e) {
  return std::visit(
      [&](const auto &n) {
        if constexpr (requires { n.name; })
          return Value{double(n.name.size())};
        else
          return Value{number(n.v)};
      },
      e.node);
}
struct Out2 {
  std::vector<std::string_view> kept;
  int eval(std::string_view n, int at);
  int num(int x);
  void plain(std::string_view n);
  int r0(const std::string &e, int n) { return eval(e, n); } // expected-error {{'this' would keep a borrow of the parameter 'e', which is lent for the call only [weavec-safe:escape]}}
  int r1(const std::string &e, int n) {
    return [&] { return eval(e, n); }(); // expected-error {{this object would keep a borrow of the parameter 'e', which is lent for the call only [weavec-safe:escape]}}
  }
  void r2(const std::string &e, int n) {
    [&] { plain(e); }(); // expected-error {{this object would keep a borrow of the parameter 'e', which is lent for the call only [weavec-safe:escape]}}
  }
};
struct Out3 {
  std::vector<std::string_view> kept;
  int eval(std::string_view n, int at);
};
int t0() {
  Out3 o;
  {
    std::string s = "a";
    o.eval(s, 1);
  }
  return o.kept[0][0]; // expected-error {{'o' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int t1() {
  Out3 o;
  {
    std::string s = "a";
    [&] { o.eval(s, 1); }();
  }
  return o.kept[0][0]; // expected-error {{'o' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
