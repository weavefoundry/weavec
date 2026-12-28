// RFC 0052 §5.1, RFC 0053, amendment 72: what a lambda changes by a call of a
// member function on the 'this' it captures is what that function's body
// changes, and an object that is only the lambdas it derives from (the visitor
// 'std::visit' is given) changes what they do.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>
template <class... Ts> struct Overloaded : Ts... {
  using Ts::operator()...;
};
template <class... Ts> Overloaded(Ts...) -> Overloaded<Ts...>;
struct Expr;
struct Number {
  double value;
};
struct Call {
  std::string function;
  std::vector<std::unique_ptr<Expr>> arguments;
};
struct Assign {
  std::string name;
  std::unique_ptr<Expr> value;
};
struct Expr {
  std::variant<Number, Call, Assign> node;
};
class Evaluator {
  std::map<std::string, std::function<double(const std::vector<double> &)>> functions_;
  std::map<std::string, double> variables_;

public:
  double generic(const Expr &e) {
    return std::visit(
        [this](const auto &node) -> double {
          using T = std::decay_t<decltype(node)>;
          if constexpr (std::is_same_v<T, Call>) {
            auto it = functions_.find(node.function);
            std::vector<double> values;
            for (const auto &argument : node.arguments)
              values.push_back(generic(*argument));
            return it->second(values);
          } else if constexpr (std::is_same_v<T, Assign>) {
            return variables_[node.name] = generic(*node.value);
          } else {
            return node.value;
          }
        },
        e.node);
  }
  double overloads(const Expr &e) {
    return std::visit(Overloaded{[](const Number &n) { return n.value; },
                                 [this](const Assign &a) { return variables_[a.name] = overloads(*a.value); },
                                 [this](const Call &c) {
                                   auto it = functions_.find(c.function); if (it == functions_.end()) return 0.0;
                                   std::vector<double> values;
                                   for (const auto &argument : c.arguments)
                                     values.push_back(overloads(*argument));
                                   return it->second(values);
                                 }},
                      e.node);
  }
  double redefines(const Expr &e) {
    return std::visit(Overloaded{[](const Number &n) { return n.value; },
                                 [this](const Assign &a) {
                                   functions_.erase(a.name);
                                   return redefines(*a.value);
                                 },
                                 [this](const Call &c) {
                                   auto it = functions_.find(c.function); if (it == functions_.end()) return 0.0;
                                   std::vector<double> values;
                                   for (const auto &argument : c.arguments)
                                     values.push_back(redefines(*argument));
                                   return it->second(values); // expected-error {{'it' points into 'functions_', which 'redefines' may have changed [weavec-safe:stale-borrow]}}
                                 }},
                      e.node);
  }
  double clears() {
    auto f = [this] {
      auto it = functions_.find("x"); if (it == functions_.end()) return 0.0;
      reset();
      return it->second({}); // expected-error {{'it' points into 'functions_', which 'reset' may have changed [weavec-safe:stale-borrow]}}
    };
    return f();
  }
  void reset() { functions_.clear(); }
};
struct Members {
  std::vector<int> v, w;
  int other(std::variant<int, char> &x) {
    int &r = v.front();
    std::visit(Overloaded{[this](int) { w.push_back(1); }, [](char) {}}, x);
    return r;
  }
  int same(std::variant<int, char> &x) {
    int &r = v.front();
    std::visit(Overloaded{[this](int) { v.push_back(1); }, [](char) {}}, x);
    return r; // expected-error {{'r' was taken from 'v' before the call to 'visit', which may call 'Overloaded{[this](int) { v.push_back(...', which may change what 'Overloaded{[this](int) { v.push_back(...' holds, 'v' [weavec-safe:stale-borrow]}}
  }
  int named(std::variant<int, char> &x) {
    int &r = v.front();
    auto visitor = Overloaded{[](int) {}, [this](char) { v.push_back(1); }};
    std::visit(visitor, x);
    return r; // expected-error {{'r' was taken from 'v' before the call to 'visit', which may call 'visitor', which may change what 'visitor' holds, 'v' [weavec-safe:stale-borrow]}}
  }
  int called() {
    int &r = v.front();
    auto visitor = Overloaded{[](int) {}, [this](char) { v.push_back(1); }};
    visitor('a');
    return r; // expected-error {{'r' was taken from 'v' before the call of 'visitor', which may change what 'visitor' holds, 'v' [weavec-safe:stale-borrow]}}
  }
  int calledOther() {
    int &r = v.front();
    auto visitor = Overloaded{[](int) {}, [this](char) { w.push_back(1); }};
    visitor('a');
    return r;
  }
};
int byReference(std::vector<int> v, std::variant<int, char> x) {
  int &r = v.front();
  std::visit(Overloaded{[&](int) { v.push_back(1); }, [](char) {}}, x);
  return r; // expected-error {{'r' was taken from 'v' before the call to 'visit', which may call 'Overloaded{[&](int) { v.push_back(1);...', which may change what 'Overloaded{[&](int) { v.push_back(1);...' holds, 'v' [weavec-safe:stale-borrow]}}
}
int throughAnother(std::vector<int> v, std::variant<int, char> x) {
  int &r = v.front();
  auto clear = [&] { v.clear(); };
  std::visit(Overloaded{[&](int) { clear(); }, [](char) {}}, x);
  return r; // expected-error {{'r' was taken from 'v' before the call to 'visit', which may call 'Overloaded{[&](int) { clear(); }, [](...', which may change what 'Overloaded{[&](int) { clear(); }, [](...' holds, 'v' [weavec-safe:stale-borrow]}}
}
