// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 195: what a lambda that the function only calls itself
// returns: a callable that it took out of a member or of a local holds what that
// one held, and one that it made what it captured.
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <weavec.h>
using F = std::function<void()>;
namespace made {F a1() { int x = 0; auto make = [&] { return F([&] { ++x; }); }; return make(); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
F a2() { int x = 0; auto make = [&] { return F([&] { ++x; }); }; F f = make(); return f; } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
int a3() { int x = 0; auto make = [&] { return F([&] { ++x; }); }; F f = make(); f(); return x; }
F a4() { int x = 0; F g = [&] { ++x; }; F f = [&] { return std::exchange(g, nullptr); }(); return f; } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}} // expected-error {{the callable that is returned captures 'x' by reference, and its type does not show it [weavec-safe:escape]}}
F a5() { int x = 0; F g = [&] { ++x; }; auto t = [&] { return std::exchange(g, nullptr); }; return t(); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}} // expected-error {{the callable that is returned captures 'x' by reference, and its type does not show it [weavec-safe:escape]}}
F a6() { int x = 0; F g = [&] { ++x; }; auto t = [&] { return std::exchange(g, nullptr); }; return [&] { return t(); }(); } // expected-error {{what is returned points into 'g', which does not outlive the function [weavec-safe:escape]}} // expected-error {{the callable that is returned captures 'x' by reference, and its type does not show it [weavec-safe:escape]}} // expected-error {{the callable that is returned captures 'x' by reference, and its type does not show it [weavec-safe:escape]}}
F a7() { int x = 0; F g = [&] { ++x; }; return [g] { return g; }(); } // expected-error {{the callable that is returned captures 'x' by reference, and its type does not show it [weavec-safe:escape]}}
F a8() { int x = 0; F g = [&] { ++x; }; return [&g] { return g; }(); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}} // expected-error {{the callable that is returned captures 'x' by reference, and its type does not show it [weavec-safe:escape]}}
F a9() { int x = 0; F g = [x] { (void)x; }; return [&g] { return g; }(); }
F b1(F &g) { return [&g] { return std::exchange(g, nullptr); }(); }
F b2(std::vector<F> &q) { return [&] { F f = std::move(q.back()); q.pop_back(); return f; }(); }
F b3(std::vector<F> &q) { int x = 0; q.push_back([&] { ++x; }); return [&] { F f = std::move(q.back()); q.pop_back(); return f; }(); } // expected-error {{the lambda is kept by 'q' and captures 'x' by reference [weavec-safe:escape]}}
std::vector<F> b4(std::vector<F> &q) { return [&] { return std::exchange(q, {}); }(); }
std::vector<F> b5() { int x = 0; std::vector<F> q; q.push_back([&] { ++x; }); return [&] { return std::exchange(q, {}); }(); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}} // expected-error {{what is returned may hold a borrow of 'x', and its type 'std::vector<std::function<void ()>>' does not show it [weavec-safe:escape]}}
class P { public:
  F c1() { return [&] { return std::exchange(one, nullptr); }(); }
  F c2() { return [this] { return one; }(); }
  F c3() { return [this] { return F([this] { ++n; }); }(); } // expected-error {{the callable that is returned captures 'this object' by reference, and its type does not show it [weavec-safe:escape]}}
  F c4() { auto t = [this] { return F([this] { ++n; }); }; F f = t(); return f; } // expected-error {{the callable that is returned captures 'this object' by reference, and its type does not show it [weavec-safe:escape]}}
  F c5() { F f = [&] { return std::exchange(one, nullptr); }(); if (f) f(); return f; }
  void c6() { F f = [&] { return std::exchange(one, nullptr); }(); one = nullptr; if (f) f(); }
 private: F one; int n = 0; };
F d1() { int x = 0; return [x]() mutable { return F([&x] { ++x; }); }(); } // expected-error {{the callable that is returned captures 'x' by reference, and its type does not show it [weavec-safe:escape]}}
struct S { int n = 0; std::string s; F one;
  F d2() { return [*this]() mutable { return F([this] { ++n; }); }(); } // expected-error {{the callable that is returned captures 'this object' by reference, and its type does not show it [weavec-safe:escape]}}
  F d3() { return [&] { return F([this] { ++n; }); }(); } // expected-error {{the callable that is returned captures 'this object' by reference, and its type does not show it [weavec-safe:escape]}}
  void d4() { F f = [&] { return F([this] { ++n; }); }(); f(); }
  void d5(std::vector<F> &out) { out.push_back([&] { return F([this] { ++n; }); }()); } // expected-error {{'[&] { return F([this] { ++this->n; })...' is kept by 'out' and holds a borrow of 'this object' [weavec-safe:escape]}}
  void d6() { one = [&] { return F([this] { ++n; }); }(); } // expected-error {{'[&] { return F([this] { ++this->n; })...' is kept by 'this->one' and holds a borrow of 'this object' [weavec-safe:escape]}}
};
std::vector<F> all; // expected-error {{every thread can reach the global 'all', and 'std::vector<F>' is not safe to share [weavec-safe:thread-share]}}
void d7() { int x = 0; all.push_back([&] { return F([&] { ++x; }); }()); } // expected-error {{'[&] { return F([&] { ++x; }); }()' is kept by 'all' and holds a borrow of 'x' [weavec-safe:escape]}}
template <class G> F call(G g) { return g(); } // expected-error {{the callable that is returned captures 'g' by reference, and its type does not show it [weavec-safe:escape]}}
F d8() { int x = 0; auto make = [&] { return F([&] { ++x; }); }; return call(make); } // expected-error {{the callable that is returned captures 'x' by reference, and its type does not show it [weavec-safe:escape]}}
void d9() { std::string t = "a"; F f; { std::string s = "x"; auto make = [&] { return F([&] { t += s; }); }; f = make(); } f(); } // expected-error {{'f' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
void e1() { std::vector<int> v{1}; int &r = v[0]; auto make = [&] { return F([&] { v.push_back(1); }); }; F f = make(); f(); r = 2; } // expected-error {{'r' was taken from 'v' before the call of 'f', which may change what 'f' holds, 'v' [weavec-safe:stale-borrow]}}
void e2() { std::vector<int> v{1}; int &r = v[0]; auto make = [&] { return F([&] { v.push_back(1); }); }; F f = make(); r = 2; f(); }
F e3() { int x = 0; auto make = [&] { return F([&] { ++x; }); }; auto two = [&] { return make(); }; return two(); } // expected-error {{the callable that is returned captures 'x' by reference, and its type does not show it [weavec-safe:escape]}}
}
namespace moved {std::thread g() { std::atomic<int> n = 0; std::thread t([&n] { ++n; }); return t; } // expected-error {{a borrow of 'n' is stored in what 'thread' keeps, which outlives it [weavec-safe:escape]}} // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::thread h() { std::atomic<int> n = 0; std::thread t([&n] { ++n; }); return std::exchange(t, {}); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::thread i() { std::atomic<int> n = 0; std::thread t([&n] { ++n; }); auto mk = [&] { return std::exchange(t, {}); }; return mk(); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}} // expected-error {{what is returned may hold a borrow of 'n', and its type 'std::thread' does not show it [weavec-safe:escape]}}
std::thread j() { std::atomic<int> n = 0; std::thread t([&n] { ++n; }); return [&] { return std::exchange(t, {}); }(); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}} // expected-error {{what is returned may hold a borrow of 'n', and its type 'std::thread' does not show it [weavec-safe:escape]}}
std::thread k() { std::atomic<int> n = 0; std::thread t([&n] { ++n; }); return [&] { return std::move(t); }(); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::thread l() { std::atomic<int> n = 0; std::thread t([&n] { ++n; }); return [&] { std::thread x = std::move(t); return x; }(); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}} // expected-error {{what is returned may hold a borrow of 'n', and its type 'std::thread' does not show it [weavec-safe:escape]}}
std::thread m() { std::atomic<int> n = 0; std::thread t([&n] { ++n; }); return [t = std::move(t)]() mutable { return std::move(t); }(); } // expected-error {{a borrow of 'n' is stored in what 'thread' keeps, which outlives it [weavec-safe:escape]}} // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
void o(std::thread &x) { std::atomic<int> n = 0; std::thread t([&n] { ++n; }); [&] { x = std::move(t); }(); } // expected-error {{a borrow of 'n' is stored in 'x', which outlives it [weavec-safe:escape]}}
void p() { std::atomic<int> n = 0; std::thread t([&n] { ++n; }); [&] { t.detach(); }(); } // expected-error {{the thread 't' is detached while it holds a reference to 'n' [weavec-safe:escape]}}
F q() { int n = 0; F t = [&n] { ++n; }; return [&] { return std::move(t); }(); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
F r() { int n = 0; F t = [&n] { ++n; }; return [t = std::move(t)]() mutable { return std::move(t); }(); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
F s() { int n = 0; F t = [&n] { ++n; }; return [t]() mutable { return std::exchange(t, {}); }(); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}} // expected-error {{the callable that is returned captures 'n' by reference, and its type does not show it [weavec-safe:escape]}}
void u(F &x) { int n = 0; F t = [&n] { ++n; }; [&] { x = t; }(); } // expected-error {{'t' is kept by 'x' and captures 'n' by reference [weavec-safe:escape]}}
}
