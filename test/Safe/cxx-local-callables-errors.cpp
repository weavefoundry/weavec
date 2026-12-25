// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note -w -ferror-limit=0 %s
//
// RFC 0053 amendment 85: what a local callable was given is followed: a call
// ends the borrows into what it changes, it ends with what it captured, it is
// kept nowhere else, and it does not replace itself while it runs.
#include <algorithm>
#include <array>
#include <condition_variable>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace assigned {
int no5() {
  std::function<int()> f;
  {
    int v = 1;
    f = [&v] { return v; };
  }
  return f(); // expected-error {{'f' points into 'v', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int no6(std::vector<int> &v) {
  std::function<void(int)> sink;
  int &r = v[0];
  sink = [&](int x) { v.push_back(x); };
  sink(1);
  return r; // expected-error {{'r' was taken from 'v' before the call of 'sink', which changes 'v' [weavec-safe:stale-borrow]}}
}
std::function<int()> no7(int v) {
  std::function<int()> f;
  f = [&v] { return v; };
  return f; // expected-error {{what is returned points into 'v', which does not outlive the function [weavec-safe:escape]}}
}
struct K {
  std::function<int()> g;
  void no8(int v) {
    std::function<int()> f;
    f = [&v] { return v; };
    g = f; // expected-error {{'f' is kept by 'this->g' and captures 'v' by reference [weavec-safe:escape]}}
  }
};
int no9(const std::function<int()> *q) {
  std::function<int()> f;
  for (int i = 0; i < 2; ++i) {
    int v = i;
    if (i == 1)
      f(); // expected-error {{'f' points into 'v', whose lifetime has ended [weavec-safe:stale-borrow]}}
    f = [&v] { return v; };
  }
  return (*q)();
}
} // namespace assigned

namespace bodies {
struct Node {
  std::string name;
  int value = 0;
  std::vector<std::unique_ptr<Node>> kids;
};
std::size_t no1() {
  std::string_view last;
  std::function<void(const std::string &, int)> walk =
      [&](const std::string &path, int n) {
        last = path;
        if (n > 0) {
          const std::string p = path + "x";
          walk(p, n - 1); // expected-error {{a borrow of 'p' is stored in 'last', which outlives it [weavec-safe:escape]}}
        }
      };
  const std::string s = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  walk(s, 2);
  return last.size();
}
std::size_t no2() {
  std::string_view last;
  auto walk = [&](auto &self, const std::string &path, int n) -> void {
    last = path;
    if (n > 0) {
      const std::string p = path + "x";
      self(self, p, n - 1); // expected-error {{a borrow of 'p' is stored in 'last', which outlives it [weavec-safe:escape]}} expected-error {{the lambda keeps what 'self' gives it in 'last', and 'self' may end it before it returns [weavec-safe:escape]}}
    }
  };
  const std::string s = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  walk(walk, s, 2); // expected-error {{the lambda keeps what 'walk' gives it in 'last', and 'walk' may end it before it returns [weavec-safe:escape]}}
  return last.size();
}
int no3() {
  std::vector<int> v{1};
  auto f = [&](auto &self, int n) -> int {
    v.push_back(n);
    int &r = v[0];
    if (n > 0)
      self(self, n - 1);
    return r; // expected-error {{'r' was taken from 'v' before the call of 'self', which changes 'v' [weavec-safe:stale-borrow]}}
  };
  return f(f, 3);
}
int no4() {
  std::vector<int> v{1};
  std::function<int(int)> f = [&](int n) -> int {
    v.push_back(n);
    int &r = v[0];
    if (n > 0)
      f(n - 1);
    return r; // expected-error {{'r' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
  };
  return f(3);
}
int no5() {
  std::vector<int> v{1};
  std::function<int(int)> f;
  f = [&](int n) -> int {
    v.push_back(n);
    int &r = v[0];
    if (n > 0)
      f(n - 1);
    return r; // expected-error {{'r' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
  };
  return f(3);
}
int no6(Node &root) {
  std::function<void(Node &, const std::string &)> w =
      [&](Node &n, const std::string &s) {
        n.name += "x";
        n.value += static_cast<int>(s.size());
      };
  w(root, root.name); // expected-error {{'root.name' is a part of 'root', which 'operator()' may change through 'root' [weavec-safe:call-alias]}}
  return 0;
}
int no9(Node &root) {
  std::vector<Node *> order;
  std::function<void(Node &)> go = [&](Node &n) {
    order.push_back(&n); // expected-error {{the address of 'n' is kept by 'push_back', and 'no9' only borrows it [weavec-safe:escape]}}
    for (auto &k : n.kids) // expected-error {{the loop over 'n.kids' continues after the call of 'go', which changes 'n' [weavec-safe:stale-borrow]}}
      go(*k); // expected-error {{'go' was taken from 'n' before the call of 'go', which changes 'n' [weavec-safe:stale-borrow]}} expected-error {{'go' may change 'n', which is passed with it [weavec-safe:call-alias]}}
  };
  go(root);
  return static_cast<int>(order.size()); // expected-error {{'order' was taken from 'root' before the call to 'operator()', which may change what 'root' owns [weavec-safe:stale-borrow]}}
}
int no10(int n) {
  std::vector<int> v{1};
  std::function<void()> a, b;
  a = [&] { v.push_back(1); };
  b = [&] { a(); };
  int &r = v[0];
  b();
  return r + n; // expected-error {{'r' was taken from 'v' before the call of 'b', which changes 'v' [weavec-safe:stale-borrow]}}
}
int no11(int n) {
  std::vector<int> v{1};
  std::function<void()> a, b;
  b = [&] { a(); };
  a = [&] { v.push_back(1); };
  int &r = v[0];
  b();
  return r + n; // expected-error {{'r' was taken from 'v' before the call of 'b', which changes 'v' [weavec-safe:stale-borrow]}}
}
int no12(int n) {
  std::vector<int> v{1};
  auto a = [&] { v.push_back(1); };
  std::function<void()> b = a;
  int &r = v[0];
  b();
  return r + n; // expected-error {{'r' was taken from 'v' before the call of 'b', which changes 'v' [weavec-safe:stale-borrow]}}
}
int no13(int n) {
  std::vector<int> v{1};
  std::function<void()> b;
  for (int i = 0; i < 2; ++i) {
    int &r = v[0];
    if (i == 1)
      b();
    n += r; // expected-error {{'r' was taken from 'v' before the call of 'b', which changes 'v' [weavec-safe:stale-borrow]}}
    b = [&] { v.push_back(1); };
  }
  return n;
}
int no14(int n) {
  std::vector<int> v{1};
  std::function<int &()> b;
  b = [&]() -> int & { return v[0]; };
  int &r = b();
  v.push_back(n);
  return r; // expected-error {{'r' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
} // namespace bodies

namespace containers {
using F = std::function<void()>;
int no3() {
  std::vector<int> v{1};
  std::vector<F> fs;
  fs.push_back([&] { v.push_back(1); });
  int &r = v[0];
  for (auto &f : fs)
    f();
  return r; // expected-error {{'r' was taken from 'v' before the call to 'operator*', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
}
int no4() {
  std::vector<int> v{1};
  std::vector<F> fs;
  fs.push_back([&] { v.push_back(1); });
  int &r = v[0];
  fs[0]();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'fs[0]', which may change what 'fs[0]' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no5() {
  std::vector<int> v{1};
  std::vector<F> fs;
  fs.push_back([&] { v.push_back(1); });
  int &r = v[0];
  std::for_each(fs.begin(), fs.end(), [](auto &f) { f(); }); // expected-error {{'fs.begin()' may change 'v', which is passed with it [weavec-safe:call-alias]}}
  return r; // expected-error {{'r' was taken from 'v' before the call to 'for_each', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
}
int no6() {
  std::vector<int> v{1};
  std::map<std::string, F> t;
  t["a"] = [&] { v.push_back(1); };
  int &r = v[0];
  for (auto &[k, f] : t)
    f();
  return r; // expected-error {{'r' was taken from 'v' before the call to 'operator*', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
}
int no7() {
  std::vector<int> v{1};
  std::map<std::string, F> t;
  t["a"] = [&] { v.push_back(1); };
  int &r = v[0];
  auto it = t.find("a");
  it->second();
  return r; // expected-error {{'r' was taken from 'v' before the call to 'operator->', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
}
int no8() {
  std::vector<F> fs;
  {
    int v = 1;
    fs.push_back([&] { ++v; });
  }
  fs[0](); // expected-error {{'fs' points into 'v', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
std::vector<F> no9() {
  int v = 1;
  std::vector<F> fs;
  fs.push_back([&] { ++v; });
  return fs; // expected-error {{what is returned points into 'v', which does not outlive the function [weavec-safe:escape]}}
}
int no10() {
  std::vector<F> fs;
  int n = 0;
  fs.push_back([&] {
    fs.clear();
    ++n;
  });
  fs[0](); // expected-error {{what 'fs[0]' holds may change 'fs' while it runs [weavec-safe:call-alias]}}
  return n;
}
int no11() {
  std::vector<F> fs;
  int n = 0;
  fs.push_back([&] {
    fs.push_back([] {});
    ++n;
  });
  for (auto &f : fs) // expected-error {{the loop over 'fs' continues after the call to 'operator*', which may call the lambda, which changes 'fs' [weavec-safe:stale-borrow]}}
    f(); // expected-error {{what 'f' holds may change 'fs' while it runs [weavec-safe:call-alias]}}
  return n;
}
void runAll(const std::vector<F> &fs) {
  for (const auto &f : fs)
    f();
}
int no12() {
  std::vector<int> v{1};
  std::vector<F> fs;
  fs.push_back([&] { v.push_back(1); });
  int &r = v[0];
  runAll(fs);
  return r; // expected-error {{'r' was taken from 'v' before the call to 'runAll', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
}
int no13() {
  std::vector<int> v{1};
  std::vector<F> fs;
  fs.push_back([&] { v.push_back(1); });
  int &r = v[0];
  auto gs = std::move(fs);
  gs[0]();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'gs[0]', which may change what 'gs[0]' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no14() {
  std::vector<int> v{1};
  std::vector<F> fs;
  fs.push_back([&] { v.push_back(1); });
  int &r = v[0];
  F g = fs[0];
  g();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'g', which may change what 'g' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no15() {
  std::vector<int> v{1};
  std::vector<F> fs;
  fs.push_back([&] { v.push_back(1); });
  int &r = v[0];
  F g;
  g = fs[0];
  g();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'g', which may change what 'g' holds, 'v' [weavec-safe:stale-borrow]}}
}
std::size_t no16() {
  std::string_view last;
  std::vector<F> fs;
  {
    std::string s = "abcabcabcabcabcabcabcabcabc";
    fs.push_back([&] { last = s; });
    fs[0]();
  }
  return last.size(); // expected-error {{'last' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t no17() {
  std::string_view last;
  {
    std::string s = "abcabcabcabcabcabcabcabcabc";
    F f;
    f = [&] { last = s; };
    f();
  }
  return last.size(); // expected-error {{'last' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t no18() {
  std::string_view last;
  {
    std::string s = "abcabcabcabcabcabcabcabcabc";
    F f = [] {}, g = [&] { last = s; };
    std::swap(f, g);
    f();
  }
  return last.size(); // expected-error {{'last' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
struct Job {
  std::string name;
  F run;
};
int no19() {
  std::vector<int> v{1};
  std::vector<Job> jobs;
  jobs.push_back({"a", [&] { v.push_back(1); }});
  int &r = v[0];
  jobs[0].run();
  return r; // expected-error {{'r' was taken from 'v' before the call to 'operator[]', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
}
int no20() {
  std::vector<int> v{1};
  Job j;
  j.run = [&] { v.push_back(1); };
  int &r = v[0];
  j.run();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'j.run', which may change what 'j.run' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no21() {
  std::vector<int> v{1};
  std::vector<std::unique_ptr<F>> fs;
  fs.push_back(std::make_unique<F>([&] { v.push_back(1); }));
  int &r = v[0];
  (*fs[0])();
  return r; // expected-error {{'r' was taken from 'v' before the call to 'operator*', which may call 'fs[0]', which may change what 'fs[0]' holds, 'v' [weavec-safe:stale-borrow]}}
}
class K {
  std::vector<F> kept_;

public:
  void no22() {
    int v = 1;
    std::vector<F> fs;
    fs.push_back([&] { ++v; });
    kept_ = fs; // expected-error {{'fs' is kept by 'this->kept_' and holds a borrow of 'v' [weavec-safe:escape]}}
  }
  void no23() {
    int v = 1;
    std::vector<F> fs;
    fs.push_back([&] { ++v; });
    kept_ = std::move(fs); // expected-error {{'std::move(fs)' is kept by 'this->kept_' and holds a borrow of 'v' [weavec-safe:escape]}}
  }
  void no24() {
    int v = 1;
    std::vector<F> fs;
    fs.push_back([&] { ++v; });
    kept_.push_back(fs[0]); // expected-error {{'fs[0]' is kept by 'this->kept_' and holds a borrow of 'v' [weavec-safe:escape]}}
  }
  void no25() {
    int v = 1;
    std::vector<F> fs;
    fs.push_back([&] { ++v; });
    kept_.swap(fs); // expected-error {{'fs' is kept by 'this->kept_' and holds a borrow of 'v' [weavec-safe:escape]}}
  }
  void no26() {
    int v = 1;
    std::vector<F> fs;
    fs.push_back([&] { ++v; });
    kept_.insert(kept_.end(), fs.begin(), fs.end()); // expected-error {{'fs.begin()' is kept by 'this->kept_' and holds a borrow of 'v' [weavec-safe:escape]}} expected-error {{'fs.end()' is kept by 'this->kept_' and holds a borrow of 'v' [weavec-safe:escape]}}
  }
  void no27() {
    int v = 1;
    std::vector<F> fs;
    fs.push_back([&] { ++v; });
    for (auto &f : fs)
      kept_.push_back(f); // expected-error {{'f' is kept by 'this->kept_' and holds a borrow of 'v' [weavec-safe:escape]}}
  }
  void no28() {
    int v = 1;
    F f;
    auto set = [&] {
      int w = 2;
      f = [&w, &v] { w += v; }; // expected-error {{the lambda is kept by 'f' and captures 'w' by reference [weavec-safe:escape]}} expected-error {{a borrow of 'w' is stored in 'f', which outlives it [weavec-safe:escape]}}
    };
    set();
    f();
  }
};
int no29(bool b) {
  std::vector<int> v{1}, w{2};
  F f;
  if (b)
    f = [&] { v.push_back(1); };
  else
    f = [&] { w.push_back(1); };
  int &r = w[0];
  f();
  return r; // expected-error {{'r' was taken from 'w' before the call of 'f', which may change what 'f' holds, 'w' [weavec-safe:stale-borrow]}}
}
int no31() {
  std::vector<int> v{1};
  std::vector<F> fs;
  fs.insert(fs.end(), [&] { v.push_back(1); });
  int &r = v[0];
  fs.back()();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'fs.back()', which may change what 'fs.back()' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no32() {
  std::vector<int> v{1};
  F fs[2];
  fs[0] = [&] { v.push_back(1); };
  int &r = v[0];
  fs[0]();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'fs[0]', which may change what 'fs[0]' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no33() {
  std::vector<int> v{1};
  std::array<F, 2> fs;
  fs[0] = [&] { v.push_back(1); };
  int &r = v[0];
  fs[0]();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'fs[0]', which may change what 'fs[0]' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no34() {
  std::vector<int> v{1};
  std::optional<F> f;
  f = [&] { v.push_back(1); };
  int &r = v[0];
  (*f)();
  return r; // expected-error {{'r' was taken from 'v' before the call of '*f', which may change what '*f' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no35() {
  std::vector<int> v{1};
  F f;
  F *p = &f;
  *p = [&] { v.push_back(1); };
  int &r = v[0];
  f();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'f', which may change what 'f' holds, 'v' [weavec-safe:stale-borrow]}}
}
} // namespace containers

namespace declared_first {
struct Node {
  int value = 0;
  std::vector<std::unique_ptr<Node>> kids;
};
std::function<int(int)> no6() {
  std::function<int(int)> fact;
  fact = [&](int k) { return k <= 1 ? 1 : k * fact(k - 1); };
  return fact; // expected-error {{what is returned points into 'fact', which does not outlive the function [weavec-safe:escape]}}
}
std::function<int(int)> no7() {
  std::function<int(int)> fact = [&](int k) {
    return k <= 1 ? 1 : k * fact(k - 1);
  };
  return fact; // expected-error {{what is returned points into 'fact', which does not outlive the function [weavec-safe:escape]}}
}
int no8() {
  std::function<int(int)> f;
  f = [&](int k) {
    f = nullptr;
    return k;
  };
  return f(1); // expected-error {{what 'f' holds may change 'f' while it runs [weavec-safe:call-alias]}}
}
int no9() {
  std::function<int(int)> g;
  {
    std::function<int(int)> f;
    f = [&](int k) { return k <= 1 ? 1 : k * f(k - 1); };
    g = f;
  }
  return g(1); // expected-error {{'g' points into 'f', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int no10() {
  std::vector<int> v{1};
  std::function<int(int)> f;
  f = [&](int k) {
    v.push_back(k);
    return k <= 1 ? 1 : f(k - 1);
  };
  const int &r = v[0];
  f(3);
  return r; // expected-error {{'r' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}
int no11() {
  std::function<int(int)> f;
  f = [&](int k) { return k <= 1 ? 1 : k * f(k - 1); };
  std::function<int(int)> g = std::move(f);
  return g(3); // expected-error {{'g' points into 'f', which was moved [weavec-safe:stale-borrow]}}
}
int no12() {
  std::function<int()> a, b;
  a = [&] {
    b = nullptr;
    return 1;
  };
  b = [&] { return a(); };
  return b(); // expected-error {{what 'b' holds may change 'b' while it runs [weavec-safe:call-alias]}}
}
} // namespace declared_first

namespace exchanged {
int no1() {
  std::vector<int> v{1};
  std::function<void()> f = [] {};
  std::function<void()> g = [&] { v.push_back(1); };
  f = g;
  int &r = v[0];
  f();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'f', which may change what 'f' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no2() {
  std::vector<int> v{1};
  std::function<void()> f = [] {};
  std::function<void()> g = [&] { v.push_back(1); };
  std::swap(f, g);
  int &r = v[0];
  f();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'f', which may change what 'f' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no3() {
  std::vector<int> v{1};
  std::function<void()> f = [] {};
  std::function<void()> g = [&] { v.push_back(1); };
  f.swap(g);
  int &r = v[0];
  f();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'f', which may change what 'f' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no4() {
  std::vector<int> v{1}, w{1};
  std::vector<int> *p = &v;
  auto f = [p] { p->push_back(1); };
  p = &w;
  int &r = v[0];
  f();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}
int no5() {
  std::vector<int> v{1};
  std::function<void()> f = [] {};
  std::function<void()> g = [&] { v.push_back(1); };
  auto set = [&] { f = g; }; // expected-error {{'g' is kept by 'f' and captures 'v' by reference [weavec-safe:escape]}}
  set();
  int &r = v[0];
  f();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'f', which may change what 'f' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no6(int x) {
  std::function<int(int)> f = [&](int k) {
    f = nullptr;
    return k + x;
  };
  return f(1); // expected-error {{what 'f' holds may change 'f' while it runs [weavec-safe:call-alias]}}
}
int no7() {
  std::vector<int> v{1};
  std::function<void()> f = [] {};
  std::function<void()> g = [&] { v.push_back(1); };
  std::function<void()> &h = f;
  h = g;
  int &r = v[0];
  f();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'f', which may change what 'f' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no8() {
  std::vector<int> v{1};
  std::function<void()> f = [] {};
  std::vector<std::function<void()>> all{[&] { v.push_back(1); }};
  for (auto &g : all)
    f = g; // expected-error {{'f' may change 'v', which is passed with it [weavec-safe:call-alias]}}
  int &r = v[0];
  f();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'f', which may change what 'f' holds, 'v' [weavec-safe:stale-borrow]}}
}
void take(std::function<void()> &f);
int no9() {
  std::vector<int> v{1};
  std::function<void()> f = [] {}, g = [&] { v.push_back(1); };
  std::tie(f) = std::tie(g);
  int &r = v[0];
  f();
  return r; // expected-error {{'r' was taken from 'v' before the call of the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
}
} // namespace exchanged

namespace generic {
struct Node {
  std::string name;
  int value = 0;
  std::vector<std::unique_ptr<Node>> kids;
};
void no11(Node &root) {
  auto set = [](Node &n, const std::string &name) {
    n.name.clear();
    n.value = static_cast<int>(name.size());
  };
  set(root, root.name); // expected-error {{'root.name' is a part of 'root', which 'operator()' may change through 'root' [weavec-safe:call-alias]}}
}
void no12(Node &root) {
  auto set = [](Node &n, const std::string &name) {
    n = Node();
    n.value = static_cast<int>(name.size());
  };
  set(root, root.name); // expected-error {{'root.name' is a part of 'root', which 'operator()' may change through 'root' [weavec-safe:call-alias]}}
}
int no13(int n) {
  std::vector<int> v{1};
  auto f = [&](auto &self, int &at) -> int {
    v.push_back(1);
    if (v.size() > 3)
      return at;
    return self(self, at);
  };
  return f(f, v[0]); // expected-error {{'f' may change 'v', which is passed with it [weavec-safe:call-alias]}}
}
int no14(int n) {
  std::function<int()> f;
  f = [&f] {
    f = nullptr;
    return 1;
  };
  return f(); // expected-error {{what 'f' holds may change 'f' while it runs [weavec-safe:call-alias]}}
}
struct Json {
  std::map<std::string, Json> members;
  std::string text;
};
class Tree {
public:
  int sum() const {
    std::function<int(const Node &)> f = [&](const Node &n) {
      int s = n.value * scale_;
      for (const auto &k : n.kids)
        s += f(*k);
      return s;
    };
    return f(root_);
  }
  void bump() {
    std::function<void(Node &)> f = [&](Node &n) {
      ++count_;
      n.value += scale_;
      for (auto &k : n.kids)
        f(*k);
    };
    f(root_);
  }
  void bump2() {
    auto f = [this](auto &self, Node &n) -> void {
      ++count_;
      for (auto &k : n.kids)
        self(self, *k);
    };
    f(f, root_);
  }

private:
  Node root_;
  int scale_ = 1;
  int count_ = 0;
};
} // namespace generic

namespace jobs {
using F = std::function<void()>;
struct Job {
  std::string name;
  F run;
  int prio = 0;
};
struct Holder {
  Job job;
  std::vector<Job> all;
};
int no8() {
  std::vector<Job> jobs;
  {
    int n = 0;
    jobs.push_back({"c", [&] { ++n; }});
  }
  jobs[0].run(); // expected-error {{'jobs' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no9() {
  Job j;
  {
    int n = 0;
    j.run = [&] { ++n; };
  }
  j.run(); // expected-error {{'j' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no10() {
  Job j;
  {
    int n = 0;
    j = {"c", [&] { ++n; }};
  }
  j.run(); // expected-error {{'j' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no11() {
  Job k;
  {
    int n = 0;
    Job j{"c", [&] { ++n; }};
    k = j;
  }
  k.run(); // expected-error {{'k' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no12() {
  Job k;
  {
    int n = 0;
    Job j{"c", [&] { ++n; }};
    k = std::move(j);
  }
  k.run(); // expected-error {{'k' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no13() {
  Job k;
  {
    int n = 0;
    Job j{"c", [&] { ++n; }};
    k.run = j.run;
  }
  k.run(); // expected-error {{'k' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no14() {
  std::vector<Job> k;
  {
    int n = 0;
    Job j{"c", [&] { ++n; }};
    k.push_back(j);
  }
  k[0].run(); // expected-error {{'k' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no15() {
  std::vector<Job> k;
  {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    k = j;
  }
  k[0].run(); // expected-error {{'k' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no16() {
  Holder k;
  {
    int n = 0;
    Job j{"c", [&] { ++n; }};
    k.all.push_back(j);
  }
  k.all[0].run(); // expected-error {{'k' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no17() {
  Holder k;
  {
    int n = 0;
    k.job.run = [&] { ++n; };
  }
  k.job.run(); // expected-error {{'k' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
Job no18() {
  int n = 0;
  Job j{"c", [&] { ++n; }};
  return j; // expected-error {{'j' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
}
Job no19() {
  int n = 0;
  return {"c", [&] { ++n; }}; // expected-error {{the lambda is kept by 'run' and captures 'n' by reference [weavec-safe:escape]}}
}
Job no20() {
  int n = 0;
  Job j;
  j.run = [&] { ++n; };
  return j; // expected-error {{'j' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
}
std::vector<Job> no21() {
  int n = 0;
  std::vector<Job> j{{"c", [&] { ++n; }}};
  return j; // expected-error {{'j' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
}
F no22() {
  int n = 0;
  std::vector<Job> j{{"c", [&] { ++n; }}};
  return j[0].run; // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
}
Holder no23() {
  int n = 0;
  Holder h;
  h.all.push_back({"c", [&] { ++n; }});
  return h; // expected-error {{'h' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
}
void no24(std::vector<Job> &out) {
  int n = 0;
  Job j{"c", [&] { ++n; }};
  out.push_back(j); // expected-error {{a borrow of 'n' is stored in 'out', which outlives it [weavec-safe:escape]}}
}
void no25(Job &out) {
  int n = 0;
  Job j{"c", [&] { ++n; }};
  out = j; // expected-error {{a borrow of 'n' is stored in 'out', which outlives it [weavec-safe:escape]}}
}
void no26(Job &out) {
  int n = 0;
  Job j{"c", [&] { ++n; }};
  out.run = j.run; // expected-error {{'j.run' is kept by 'out.run' and holds a borrow of 'n' [weavec-safe:escape]}}
}
void no27(Job &out) {
  int n = 0;
  out = Job{"c", [&] { ++n; }}; // expected-error {{the lambda is kept by 'run' and captures 'n' by reference [weavec-safe:escape]}}
}
void no28(Job *out) {
  int n = 0;
  *out = Job{"c", [&] { ++n; }}; // expected-error {{the lambda is kept by 'run' and captures 'n' by reference [weavec-safe:escape]}}
}
void take(Job j);
void no29() {
  int n = 0;
  Job j{"c", [&] { ++n; }};
  take(j); // expected-error {{a borrow of 'n' is stored in what 'take' keeps, which outlives it [weavec-safe:escape]}}
}
void no30() {
  int n = 0;
  take({"c", [&] { ++n; }}); // expected-error {{the lambda is kept by 'run' and captures 'n' by reference [weavec-safe:escape]}}
}
int no31() {
  std::vector<int> v{1};
  Job j{"c", [&] { v.push_back(1); }};
  int &r = v[0];
  j.run();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'j.run', which may change what 'j.run' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no32() {
  std::vector<int> v{1};
  std::vector<Job> j{{"c", [&] { v.push_back(1); }}};
  int &r = v[0];
  for (auto &x : j)
    x.run();
  return r; // expected-error {{'r' was taken from 'v' before the call to 'end', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
}
int no33() {
  std::vector<int> v{1};
  std::map<std::string, Job> t{{"a", {"a", [&] { v.push_back(1); }}}};
  int &r = v[0];
  t["a"].run();
  return r; // expected-error {{'r' was taken from 'v' before the call to 'operator[]', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
}
int no34() {
  std::vector<int> v{1};
  F fs[] = {[&] { v.push_back(1); }};
  int &r = v[0];
  fs[0]();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'fs[0]', which may change what 'fs[0]' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no35() {
  std::vector<Job> jobs;
  int n = 0;
  jobs.push_back({"c", [&] {
                    jobs.clear();
                    ++n;
                  }});
  jobs[0].run(); // expected-error {{what 'jobs[0].run' holds may change 'jobs' while it runs [weavec-safe:call-alias]}}
  return n;
}
class K {
  std::vector<Job> all_;
  Job one_;

public:
  void no36() {
    int n = 0;
    Job j{"c", [&] { ++n; }};
    all_.push_back(j); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no37() {
    int n = 0;
    Job j;
    j.run = [&] { ++n; };
    all_.push_back(std::move(j)); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no38() {
    int n = 0;
    Job j;
    j.run = [&] { ++n; };
    one_ = j; // expected-error {{a borrow of 'n' is stored in 'this->one_', which outlives it [weavec-safe:escape]}}
  }
  void no39() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    all_ = std::move(j); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no40() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    std::swap(all_, j); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no41() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    for (auto &x : j)
      all_.push_back(x); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no42() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    all_.insert(all_.end(), j.begin(), j.end()); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no43() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    one_.run = j[0].run; // expected-error {{'j[0].run' is kept by 'this->one_.run' and holds a borrow of 'n' [weavec-safe:escape]}}
  }
  void no44() {
    int n = 0;
    all_.push_back({"c", [&] { ++n; }}); // expected-error {{the lambda is kept by 'run' and captures 'n' by reference [weavec-safe:escape]}}
  }
};
int no45() {
  auto p = std::make_unique<Job>(Job{"c", {}});
  {
    int n = 0;
    p->run = [&] { ++n; };
  }
  p->run(); // expected-error {{'p' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no46() {
  std::vector<std::unique_ptr<Job>> p;
  {
    int n = 0;
    p.push_back(std::make_unique<Job>(Job{"c", [&] { ++n; }})); // expected-error {{the lambda is kept by 'run' and captures 'n' by reference [weavec-safe:escape]}}
  }
  p[0]->run();
  return 0;
}
std::size_t no47() {
  std::string_view last;
  std::vector<Job> j;
  {
    std::string s = "abcabcabcabcabcabcabcabcabcabc";
    j.push_back({"c", [&] { last = s; }});
    j[0].run();
    j.clear();
  }
  return last.size(); // expected-error {{'last' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t no48() {
  std::string_view last;
  Job j;
  {
    std::string s = "abcabcabcabcabcabcabcabcabcabc";
    j.run = [&] { last = s; };
    j.run();
  }
  return last.size(); // expected-error {{'last' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
} // namespace jobs

namespace kept {
using F = std::function<void()>;
struct I {
  std::vector<F> t;
  F one;
};
int no1() {
  I i;
  {
    int x = 0;
    std::vector<F> f;
    f.push_back([&x] { ++x; });
    f.swap(i.t);
  }
  i.t[0](); // expected-error {{'i' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no2() {
  I i;
  {
    int x = 0;
    F f;
    f = [&x] { ++x; };
    i.one = f;
  }
  i.one(); // expected-error {{'i' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no3() {
  std::pair<F, int> p;
  {
    int x = 0;
    p.first = [&x] { ++x; };
  }
  p.first(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no4() {
  std::optional<F> p;
  {
    int x = 0;
    p.emplace([&x] { ++x; });
  }
  (*p)(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no5() {
  std::map<int, std::vector<F>> p;
  {
    int x = 0;
    p[1].push_back([&x] { ++x; });
  }
  p[1][0](); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no6() {
  std::vector<F> a, b;
  {
    int x = 0;
    a.push_back([&x] { ++x; });
  }
  b = std::move(a); // expected-error {{'a' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  b[0]();
  return 0;
}
int no7() {
  std::vector<F> a;
  {
    int x = 0;
    F f;
    f = [&x] { ++x; };
    a.push_back(std::move(f));
  }
  a[0](); // expected-error {{'a' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
F no8() {
  int x = 0;
  F f;
  f = [&x] { ++x; };
  F g;
  g = f;
  return g; // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
}
void no9(std::vector<F> &out) {
  int x = 0;
  F f;
  f = [&x] { ++x; };
  out.push_back(f); // expected-error {{'f' is kept by 'out' and captures 'x' by reference [weavec-safe:escape]}}
}
void no10(std::vector<F> &out) {
  int x = 0;
  std::vector<F> f;
  f.push_back([&x] { ++x; });
  out = f; // expected-error {{'f' is kept by 'out' and holds a borrow of 'x' [weavec-safe:escape]}}
}
F glob; // expected-error {{every thread can reach the global 'glob', and 'F' is not safe to share [weavec-safe:thread-share]}}
void no11() {
  int x = 0;
  F f;
  f = [&x] { ++x; };
  glob = f; // expected-error {{'f' is kept by 'glob' and captures 'x' by reference [weavec-safe:escape]}}
}
void no12() {
  int x = 0;
  static F f; // expected-error {{every thread can reach the global 'f', and 'F' is not safe to share [weavec-safe:thread-share]}}
  f = [&x] { ++x; }; // expected-error {{the lambda is kept by 'f' and captures 'x' by reference [weavec-safe:escape]}}
}
int no13() {
  std::shared_ptr<std::vector<F>> p = std::make_shared<std::vector<F>>();
  {
    int x = 0;
    p->push_back([&x] { ++x; }); // expected-error {{the lambda is kept by 'p' and captures 'x' by reference [weavec-safe:escape]}}
  }
  (*p)[0]();
  return 0;
}
int no14() {
  std::unique_ptr<std::vector<F>> p = std::make_unique<std::vector<F>>();
  {
    int x = 0;
    p->push_back([&x] { ++x; });
  }
  (*p)[0](); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no15() {
  std::unique_ptr<F> p = std::make_unique<F>();
  {
    int x = 0;
    *p = [&x] { ++x; };
  }
  (*p)(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
void no16(F f) {
  int x = 0;
  f = [&x] { ++x; };
  glob = f; // expected-error {{'f' is kept by 'glob' and holds a borrow of 'x' [weavec-safe:escape]}}
}
void no17(F &f) {
  int x = 0;
  f = [&x] { ++x; }; // expected-error {{the lambda is kept by 'f' and captures 'x' by reference [weavec-safe:escape]}}
}
void no18(F &&f) {
  int x = 0;
  f = [&x] { ++x; }; // expected-error {{the lambda is kept by 'f' and captures 'x' by reference [weavec-safe:escape]}}
}
int no19() {
  std::variant<int, F> p;
  {
    int x = 0;
    p = F([&x] { ++x; });
  }
  std::get<F>(p)(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no20() {
  std::vector<int> v{1};
  F f;
  f = [&v] { v.push_back(1); };
  for (int &e : v) { // expected-error {{the loop over 'v' continues after the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
    f();
    ++e; // expected-error {{'e' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
  }
  return 0;
}
int no21() {
  std::vector<int> v{1};
  F f;
  f = [&v] { v.push_back(1); };
  auto g = [&f] { f(); };
  int &r = v[0];
  g();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'g', which changes 'v' [weavec-safe:stale-borrow]}}
}
int no22() {
  std::vector<int> v{1};
  F f;
  auto g = [&f] { f(); };
  f = [&v] { v.push_back(1); };
  int &r = v[0];
  g();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'g', which changes 'v' [weavec-safe:stale-borrow]}}
}
int no23() {
  std::vector<int> v{1};
  F f;
  auto g = [&] { f = [&v] { v.push_back(1); }; }; // expected-error {{the lambda is kept by 'f' and captures 'v' by reference [weavec-safe:escape]}}
  int &r = v[0];
  g();
  f();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'g', which changes 'v' [weavec-safe:stale-borrow]}}
}
int no24() {
  std::vector<int> v{1};
  std::vector<F> fs;
  auto add = [&](F h) { fs.push_back(std::move(h)); };
  add([&v] { v.push_back(1); });
  int &r = v[0];
  fs[0]();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'fs[0]', which may change what 'fs[0]' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no25() {
  std::vector<F> fs;
  auto add = [&](const F &h) { fs.push_back(h); }; // expected-error {{'fs' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
  {
    int x = 0;
    add([&x] { ++x; });
  }
  fs[0](); // expected-error {{'fs' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no26() {
  std::vector<std::string> s{"a"};
  std::string_view l;
  F f;
  f = [&] { l = s[0]; };
  f();
  s.clear();
  return (int)l.size(); // expected-error {{'l' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int no27() {
  std::vector<int> v{1};
  F f, g;
  f = [&v] { v.push_back(1); };
  g = std::exchange(f, nullptr);
  int &r = v[0];
  g();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'g', which may change what 'g' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no28() {
  std::vector<int> v{1};
  std::vector<F> fs{F([&v] { v.push_back(1); })};
  int &r = v[0];
  fs[0]();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'fs[0]', which may change what 'fs[0]' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no29() {
  std::vector<int> v{1};
  std::vector<F> fs(2);
  std::fill(fs.begin(), fs.end(), [&v] { v.push_back(1); }); // expected-error {{the lambda is kept by 'fs.end()' and captures 'v' by reference [weavec-safe:escape]}} expected-error {{a borrow of 'v' is stored in 'fs.end()', which outlives it [weavec-safe:escape]}}
  int &r = v[0];
  fs[0]();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'fs[0]', which may change what 'fs[0]' holds, 'v' [weavec-safe:stale-borrow]}}
}
int no30() {
  std::vector<int> v{1};
  std::vector<F> fs, gs;
  gs.push_back([&v] { v.push_back(1); });
  std::copy(gs.begin(), gs.end(), std::back_inserter(fs));
  int &r = v[0];
  fs[0]();
  return r; // expected-error {{'r' was taken from 'v' before the call of the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
}
int no31() {
  std::vector<F> fs, gs;
  {
    int x = 0;
    gs.push_back([&x] { ++x; });
    std::ranges::copy(gs, std::back_inserter(fs));
  }
  fs[0]();
  return 0;
}
template <class T> void addTo(std::vector<T> &to, T x) {
  to.push_back(std::move(x)); // expected-error {{'to' would keep 'x', which may hold borrows of its caller's locals [weavec-safe:escape]}}
}
int no32() {
  std::vector<F> fs;
  {
    int x = 0;
    F f;
    f = [&x] { ++x; };
    addTo(fs, f);
  }
  fs[0](); // expected-error {{'fs' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no36() {
  std::vector<F> todo;
  int n = 0;
  todo.push_back([&] {
    if (++n < 5)
      todo.push_back([&n] { ++n; }); // expected-error {{the lambda is kept by 'todo' and captures 'n' by reference [weavec-safe:escape]}}
  });
  while (!todo.empty()) {
    F t = std::move(todo.back());
    todo.pop_back();
    t();
  }
  return n;
}
} // namespace kept

namespace lent {
using F = std::function<void()>;
void runAll(const std::vector<F> &fs);
struct J {
  F run;
};
void runJ(const std::vector<J> &fs);
void runP(const F &a, const F &b);
int no10() {
  std::vector<F> fs;
  fs.push_back([&] { fs.clear(); });
  runAll(fs); // expected-error {{what 'fs' holds may change 'fs' while it runs [weavec-safe:call-alias]}}
  return 0;
}
int no11() {
  std::vector<int> v{1};
  std::vector<F> fs;
  fs.push_back([&] { v.push_back(1); });
  int &r = v[0];
  fs.push_back([&r] { r = 2; });
  runAll(fs); // expected-error {{'fs' holds a callable that points into 'v', which another it holds may change [weavec-safe:call-alias]}}
  return 0;
}
int no12() {
  std::vector<int> v{1};
  std::vector<F> fs;
  fs.push_back([&] { v.push_back(1); });
  fs.push_back([&r = v[0]] { r = 2; });
  runAll(fs); // expected-error {{'fs' holds a callable that points into 'v', which another it holds may change [weavec-safe:call-alias]}}
  return 0;
}
int no13() {
  std::vector<J> fs;
  fs.push_back({[&] { fs.clear(); }});
  runJ(fs); // expected-error {{what 'fs' holds may change 'fs' while it runs [weavec-safe:call-alias]}}
  return 0;
}
int no14() {
  std::vector<int> v{1};
  std::vector<J> fs;
  fs.push_back({[&] { v.push_back(1); }});
  fs.push_back({[&r = v[0]] { r = 2; }});
  runJ(fs); // expected-error {{'fs' holds a callable that points into 'v', which another it holds may change [weavec-safe:call-alias]}} expected-error {{'fs' holds a callable that uses 'v', and 'runJ' may keep a copy of it [weavec-safe:escape]}}
  return 0;
}
int no15() {
  std::vector<int> v{1};
  F a = [&] { v.push_back(1); };
  F b = [&r = v[0]] { r = 2; };
  runP(a, b); // expected-error {{'a' may change 'v', which is passed with it [weavec-safe:call-alias]}}
  return 0;
}
int no16() {
  std::vector<int> v{1};
  std::vector<F> fs;
  fs.push_back([&] { v.push_back(1); });
  fs.push_back([&r = v[0]] { r = 2; });
  fs[0]();
  fs[1](); // expected-error {{'fs' was taken from 'v' before the call of 'fs[0]', which may change what 'fs[0]' holds, 'v' [weavec-safe:stale-borrow]}}
  return 0;
}
int no17() {
  std::vector<int> v{1};
  std::vector<F> fs;
  fs.push_back([&] { v.push_back(1); });
  fs.push_back([&r = v[0]] { r = 2; });
  for (auto &f : fs) // expected-error {{the loop over 'fs' continues after the call to 'operator*', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
    f(); // expected-error {{'f' was taken from 'v' before the call to 'operator*', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
  return 0;
}
int no18() {
  std::vector<int> v{1};
  std::vector<F> fs{[&] { v.push_back(1); }, [&r = v[0]] { r = 2; }};
  runAll(fs); // expected-error {{'fs' holds a callable that points into 'v', which another it holds may change [weavec-safe:call-alias]}}
  return 0;
}
int no19() {
  std::vector<int> v{1};
  std::vector<J> fs{{[&] { v.push_back(1); }}, {[&r = v[0]] { r = 2; }}};
  for (auto &f : fs) // expected-error {{the loop over 'fs' continues after the call to 'end', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
    f.run(); // expected-error {{'f' was taken from 'v' before the call to 'end', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
  return 0;
}
} // namespace lent

namespace library {
using F = std::function<void()>;
struct Job {
  std::string name;
  F run;
  int prio = 0;
};
void give(Job &to, const Job &from) { to = from; }
void give2(std::vector<Job> &to, const std::vector<Job> &from) {
  to.insert(to.end(), from.begin(), from.end());
}
void give3(std::vector<Job> &to, std::vector<Job> from) {
  to = std::move(from);
}
class K {
  std::vector<Job> all_;
  Job one_;

public:
  void no1() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    std::swap(all_, j); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no2() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    auto old = std::exchange(all_, std::move(j)); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no3() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    std::copy(j.begin(), j.end(), std::back_inserter(all_)); // expected-error {{a borrow of 'n' is stored in 'std::back_inserter(this->all_)', which outlives it [weavec-safe:escape]}}
  }
  void no4() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    std::move(j.begin(), j.end(), std::back_inserter(all_)); // expected-error {{a borrow of 'n' is stored in 'std::back_inserter(this->all_)', which outlives it [weavec-safe:escape]}}
  }
  void no5() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    std::ranges::copy(j, std::back_inserter(all_)); // expected-error {{a borrow of 'n' is stored in 'std::back_inserter(this->all_)', which outlives it [weavec-safe:escape]}}
  }
  void no6() {
    int n = 0;
    Job j{"c", [&] { ++n; }};
    std::swap(one_, j); // expected-error {{a borrow of 'n' is stored in 'this->one_', which outlives it [weavec-safe:escape]}}
  }
  void no7() {
    int n = 0;
    Job j{"c", [&] { ++n; }};
    give(one_, j); // expected-error {{'j' holds a callable that uses 'n', and 'give' may keep a copy of it [weavec-safe:escape]}}
  }
  void no8() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    give2(all_, j); // expected-error {{'j' holds a callable that uses 'n', and 'give2' may keep a copy of it [weavec-safe:escape]}}
  }
  void no9() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    give3(all_, j); // expected-error {{a borrow of 'n' is stored in what 'give3' keeps, which outlives it [weavec-safe:escape]}}
  }
  void no10() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    all_.swap(j); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no11() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    j.swap(all_); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no12() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    std::swap(all_[0], j[0]); // expected-error {{a borrow of 'n' is stored in 'this->all_[0]', which outlives it [weavec-safe:escape]}}
  }
  void no13() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    std::iter_swap(all_.begin(), j.begin()); // expected-error {{a borrow of 'n' is stored in 'this->all_.begin()', which outlives it [weavec-safe:escape]}}
  }
  void no14() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    std::swap_ranges(all_.begin(), all_.end(), j.begin()); // expected-error {{a borrow of 'n' is stored in 'this->all_.begin()', which outlives it [weavec-safe:escape]}} expected-error {{a borrow of 'n' is stored in 'this->all_.end()', which outlives it [weavec-safe:escape]}}
  }
  void no15() {
    int n = 0;
    std::list<Job> j{{"c", [&] { ++n; }}};
    std::list<Job> l;
    l.splice(l.begin(), j);
    all_.push_back(l.front()); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no16() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    auto &x = j[0];
    all_.push_back(std::move(x)); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no17() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    const Job x = j[0];
    all_.push_back(x); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no18() {
    int n = 0;
    std::vector<Job> j{{"c", [&] { ++n; }}};
    auto x = j.at(0);
    all_.push_back(x); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no19() {
    int n = 0;
    std::queue<Job> j;
    j.push({"c", [&] { ++n; }});
    auto x = std::move(j.front());
    all_.push_back(x); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no20() {
    int n = 0;
    std::optional<Job> j;
    j = Job{"c", [&] { ++n; }};
    all_.push_back(*j); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no21() {
    int n = 0;
    std::optional<Job> j;
    j.emplace("c", [&] { ++n; });
    all_.push_back(*j); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no22() {
    int n = 0;
    std::vector<Job> j;
    j.emplace_back("c", [&] { ++n; });
    all_.push_back(j[0]); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no23() {
    int n = 0;
    std::vector<Job> j;
    j.push_back(Job{"c", [&] { ++n; }});
    all_.push_back(j[0]); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no24() {
    int n = 0;
    std::vector<Job> j;
    Job &x = j.emplace_back();
    x.run = [&] { ++n; };
    all_.push_back(j[0]); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no25() {
    int n = 0;
    std::map<int, Job> j;
    j[0].run = [&] { ++n; };
    all_.push_back(j[0]); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no26() {
    int n = 0;
    std::map<int, Job> j;
    j[0].run = [&] { ++n; };
    for (auto &[k, v] : j)
      all_.push_back(v); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no27() {
    int n = 0;
    auto j = std::make_shared<Job>();
    j->run = [&] { ++n; }; // expected-error {{the lambda is kept by 'j->run' and captures 'n' by reference [weavec-safe:escape]}}
    all_.push_back(*j);
  }
  void no28() {
    int n = 0;
    auto make = [&] { return Job{"c", [&] { ++n; }}; }; // expected-error {{the lambda is kept by 'run' and captures 'n' by reference [weavec-safe:escape]}}
    all_.push_back(make());
  }
  void no29() {
    int n = 0;
    std::vector<Job> j;
    auto add = [&j](Job x) { j.push_back(std::move(x)); };
    Job y{"c", [&] { ++n; }};
    add(y);
    all_.push_back(j[0]); // expected-error {{a borrow of 'n' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void no30() {
    int n = 0;
    std::vector<Job> j;
    {
      Job y{"c", [&] { ++n; }};
      j.push_back(y);
    }
    auto l = [&] { all_.push_back(j[0]); }; // expected-error {{'this->all_' would keep a callable that holds a borrow of 'n' [weavec-safe:escape]}}
    l();
  }
  void no31() {
    int n = 0;
    Job y{"c", [&] { ++n; }};
    auto l = [this, y] { all_.push_back(y); }; // expected-error {{'this->all_' would keep a callable that holds a borrow of 'n' [weavec-safe:escape]}}
    l();
  }
};
} // namespace library

namespace swapped {
using F = std::function<void()>;
struct I {
  std::vector<F> t;
  F one;
};
struct V {
  std::vector<std::string_view> t;
};
int no1() {
  I i;
  {
    int x = 0;
    F f = [&x] { ++x; };
    f.swap(i.one);
  }
  i.one(); // expected-error {{'i' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no2() {
  I i;
  {
    int x = 0;
    F f = [&x] { ++x; };
    std::swap(f, i.one);
  }
  i.one(); // expected-error {{'i' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no3() {
  I i;
  {
    int x = 0;
    F f = [&x] { ++x; };
    std::swap(i.one, f);
  }
  i.one(); // expected-error {{'i' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no4() {
  V i;
  {
    std::string s = "x";
    std::vector<std::string_view> f{s};
    f.swap(i.t);
  }
  return (int)i.t[0].size(); // expected-error {{'i' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
class K {
  F one;
  std::vector<F> t;

public:
  void no5() {
    int x = 0;
    F f = [&x] { ++x; };
    f.swap(one); // expected-error {{a borrow of 'x' is stored in 'this->one', which outlives it [weavec-safe:escape]}}
  }
  void no6() {
    int x = 0;
    F f = [&x] { ++x; };
    std::swap(one, f); // expected-error {{a borrow of 'x' is stored in 'this->one', which outlives it [weavec-safe:escape]}}
  }
  void no7() {
    int x = 0;
    F f = [&x] { ++x; };
    one.swap(f); // expected-error {{'f' is kept by 'this->one' and holds a borrow of 'x' [weavec-safe:escape]}}
  }
  void no8() {
    int x = 0;
    std::vector<F> f;
    f.push_back([&x] { ++x; });
    f.swap(t); // expected-error {{a borrow of 'x' is stored in 'this->t', which outlives it [weavec-safe:escape]}}
  }
};
void give(F &to, const F &from) { to = from; } // expected-error {{'to' would keep 'from', which may hold borrows of its caller's locals [weavec-safe:escape]}}
int no9() {
  I i;
  {
    int x = 0;
    F f = [&x] { ++x; };
    give(i.one, f);
  }
  i.one(); // expected-error {{'i' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no10() {
  F g;
  {
    int x = 0;
    F f = [&x] { ++x; };
    give(g, f);
  }
  g(); // expected-error {{'g' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
} // namespace swapped

namespace unknown {
struct Node {
  std::string name;
  int value = 0;
  std::vector<std::unique_ptr<Node>> kids;
};
void no1(const std::function<void(Node &, const std::string &)> &w,
         Node &root) {
  w(root, root.name); // expected-error {{'root.name' is a part of 'root', which 'operator()' may change through 'root' [weavec-safe:call-alias]}}
}
void no7(const std::function<void(std::vector<int> &, int &)> &w,
         std::vector<int> &v) {
  w(v, v[0]); // expected-error {{'v[0]' points into 'v', which 'operator()' may change through 'v' [weavec-safe:call-alias]}}
}
} // namespace unknown
