// A callable that is given to a chain of calls on a temporary object, which
// puts it in what it refers to: the local that keeps it holds its borrows
// (RFC 0053 amendment 258).
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
using Action = std::function<int(int)>;
struct Rule {
  std::string out;
  Action action;
};
class Ref {
  Rule &rule_;

public:
  explicit Ref(Rule &rule) : rule_(rule) {}
  Ref &by(Action a) {
    rule_.action = std::move(a);
    return *this;
  }
  Ref &to(std::string s) {
    rule_.out = std::move(s);
    return *this;
  }
};
class B {
  std::map<std::string, std::unique_ptr<Rule>> rules_;
  std::vector<Rule> flat_;

public:
  Ref rule(std::string s) {
    auto &r = rules_[s];
    r = std::make_unique<Rule>();
    return Ref(*r);
  }
  Rule &plain(std::string s) {
    auto &r = rules_[s];
    r = std::make_unique<Rule>();
    return *r;
  }
  void add(std::string s, Action a) { rule(std::move(s)).by(std::move(a)); }
  int run() {
    int n = 0;
    for (auto &[k, r] : rules_)
      n += r->action(1);
    return n;
  }
};
int g1() {
  int n = 0;
  Rule r;
  Ref(r).by([&n](int k) { return n += k; });
  return r.action(1);
}
int g2() {
  int n = 0;
  Rule r;
  Ref ref(r);
  ref.by([&n](int k) { return n += k; });
  return r.action(1);
}
int g3() {
  int n = 0;
  B b;
  b.rule("x").by([&n](int k) { return n += k; });
  return b.run();
}
int g4() {
  int n = 0;
  B b;
  const auto f = [&n](int k) { return n += k; };
  b.rule("x").to("y").by(f);
  return b.run();
}
int g5() {
  int n = 0;
  B b;
  b.plain("x").action = [&n](int k) { return n += k; };
  return b.run();
}
int g6() {
  int n = 0;
  B b;
  Ref r = b.rule("x");
  r.by([&n](int k) { return n += k; });
  return b.run();
}
int g7() {
  int n = 0;
  B b;
  b.add("x", [&n](int k) { return n += k; });
  return b.run();
}
int b1() {
  B b;
  {
    int n = 0;
    b.rule("x").by([&n](int k) { return n += k; });
  }
  // expected-error@+1 {{'b' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return b.run();
}
void b2(B &b) {
  int n = 0;
  // expected-error@+1 {{the lambda is kept by what 'by' keeps and captures 'n' by reference [weavec-safe:escape]}}
  b.rule("x").by([&n](int k) { return n += k; });
}
int b3() {
  B b;
  int n = 0;
  b.rule("x").by([&n](int k) { return n += k; });
  return b.run();
}
int b4() {
  Rule r;
  {
    int n = 0;
    Ref(r).by([&n](int k) { return n += k; });
  }
  // expected-error@+1 {{'r' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return r.action(1);
}
