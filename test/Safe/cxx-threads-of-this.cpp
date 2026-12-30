// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046 amendment 59: a thread that uses the object it was started in refers
// to it wherever it goes: it is not detached, returned or stored elsewhere. One
// that a lambda of the function returns is followed to where it is called.
#include <atomic>
#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <weavec.h>
using F = std::function<void()>;
namespace members {std::vector<std::thread> &pool();
class Q { public: Q() : t([this] { run(); }) {} ~Q() { if (t.joinable()) t.join(); }
  Q(const Q &) = delete; Q &operator=(const Q &) = delete;
  std::thread a() { std::lock_guard l(m_); { auto r = std::exchange(t, {}); t = {}; return r; }; } // expected-error {{'this' is kept by what 'thread' keeps, and 'a' only borrows it [weavec-safe:escape]}} // expected-error {{what is returned may hold a borrow of 'this object', and its type 'std::thread' does not show it [weavec-safe:escape]}}
  std::thread b() { std::lock_guard l(m_); return std::exchange(t, {}); } // expected-error {{what is returned may hold a borrow of 'this object', and its type 'std::thread' does not show it [weavec-safe:escape]}}
  std::thread c() { std::lock_guard l(m_); return std::exchange(t, std::thread()); } // expected-error {{what is returned may hold a borrow of 'this object', and its type 'std::thread' does not show it [weavec-safe:escape]}}
  std::thread d() { std::lock_guard l(m_); std::thread x = std::exchange(t, {}); return x; } // expected-error {{'this' is kept by what 'thread' keeps, and 'd' only borrows it [weavec-safe:escape]}} // expected-error {{what is returned may hold a borrow of 'this object', and its type 'std::thread' does not show it [weavec-safe:escape]}}
  std::thread e() { std::lock_guard l(m_); std::thread x; x.swap(t); return x; } // expected-error {{'this' is kept by what 'thread' keeps, and 'e' only borrows it [weavec-safe:escape]}} // expected-error {{what is returned may hold a borrow of 'this object', and its type 'std::thread' does not show it [weavec-safe:escape]}}
  std::thread f() { std::lock_guard l(m_); std::thread x; std::swap(x, t); return x; } // expected-error {{'this' is kept by what 'thread' keeps, and 'f' only borrows it [weavec-safe:escape]}} // expected-error {{what is returned may hold a borrow of 'this object', and its type 'std::thread' does not show it [weavec-safe:escape]}}
  void g(std::thread &x) { std::lock_guard l(m_); x = std::exchange(t, {}); } // expected-error {{'this' is kept by what 'operator=' keeps, and 'g' only borrows it [weavec-safe:escape]}}
  void h(std::thread &x) { std::lock_guard l(m_); x.swap(t); } // expected-error {{'this' is kept by 'x', and 'h' only borrows it [weavec-safe:escape]}} // expected-error {{'this->t' would keep 'x', which may hold borrows of its caller's locals [weavec-safe:escape]}}
  void i(std::thread &x) { std::lock_guard l(m_); std::swap(x, t); } // expected-error {{'this' is kept by 'x', and 'i' only borrows it [weavec-safe:escape]}} // expected-error {{'this->t' would keep 'x', which may hold borrows of its caller's locals [weavec-safe:escape]}}
  void j(std::vector<std::thread> &x) { std::lock_guard l(m_); x.push_back(std::move(t)); } // expected-error {{'this' is kept by 'x', and 'j' only borrows it [weavec-safe:escape]}} // expected-error {{'t' is left moved when the function returns [weavec-safe:owner-moved]}}
  void k() { std::lock_guard l(m_); t.detach(); } // expected-error {{the thread 'this->t' is detached while it holds a reference to 'this object' [weavec-safe:escape]}}
  void l() { std::lock_guard l(m_); std::thread x = std::exchange(t, {}); x.detach(); } // expected-error {{the thread 'x' is detached while it holds a reference to 'this object' [weavec-safe:escape]}}
  void m() { std::lock_guard l(m_); std::thread x = std::exchange(t, {}); x.join(); }
  void n() { std::lock_guard l(m_); std::thread x = std::exchange(t, {}); if (x.joinable()) x.join(); }
  std::thread &o() { return t; } // expected-error {{'t' is used without a lock on 'm_' [weavec-safe:lock-held]}}
  std::thread *p() { return &t; } // expected-error {{'t' is used without a lock on 'm_' [weavec-safe:lock-held]}}
  void q(Q &other) { std::lock_guard l(m_); std::swap(other.t, t); } // expected-error {{'t' is used without a lock on 'm_' [weavec-safe:lock-held]}} // expected-error {{'this' is kept by 'other.t', and 'q' only borrows it [weavec-safe:escape]}} // expected-error {{the address of 'other' is kept by 'this->t', and 'q' only borrows it [weavec-safe:escape]}}
  void r(Q &other) { std::lock_guard l(m_); other.t = std::exchange(t, {}); } // expected-error {{'t' is used without a lock on 'm_' [weavec-safe:lock-held]}} // expected-error {{'this' is kept by what 'operator=' keeps, and 'r' only borrows it [weavec-safe:escape]}}
 private: void run() { std::lock_guard l(m_); } std::mutex m_; std::thread t; };
class W { public: W() { for (int i = 0; i < 3; ++i) w_.emplace_back([this] { run(); }); } ~W() { stop(); }
  W(const W &) = delete; W &operator=(const W &) = delete;
  void stop() { std::vector<std::thread> w; { std::lock_guard l(m_); w.swap(w_); } for (auto &t : w) t.join(); }
  void stop2() { std::vector<std::thread> w; { std::lock_guard l(m_); std::swap(w, w_); } for (auto &t : w) t.join(); }
  void stop3() { std::vector<std::thread> w; { std::lock_guard l(m_); w = std::exchange(w_, {}); } for (auto &t : w) t.join(); }
  void add() { std::thread t([this] { run(); }); std::lock_guard l(m_); w_.push_back(std::move(t)); }
  void restart() { std::thread old; { std::lock_guard l(m_); old = std::exchange(one_, std::thread([this] { run(); })); } if (old.joinable()) old.join(); }
  std::vector<std::thread> a() { std::lock_guard l(m_); return std::exchange(w_, {}); } // expected-error {{what is returned may hold a borrow of 'this object', and its type 'std::vector<std::thread>' does not show it [weavec-safe:escape]}}
  void b() { std::lock_guard l(m_); for (auto &t : w_) t.detach(); } // expected-error {{the thread 't' is detached while it holds a reference to 'this object' [weavec-safe:escape]}}
  void c() { std::lock_guard l(m_); w_.back().detach(); w_.pop_back(); } // expected-error {{the thread 'this->w_.back()' is detached while it holds a reference to 'this object' [weavec-safe:escape]}}
 private: void run() { std::lock_guard l(m_); } std::mutex m_; std::thread one_; std::vector<std::thread> w_; };
class N { public: void go(int n) { std::lock_guard l(m_); t_ = std::thread([n] { (void)n; }); }
  std::thread take() { std::lock_guard l(m_); return std::exchange(t_, {}); }
  void drop() { std::lock_guard l(m_); if (t_.joinable()) t_.detach(); }
 private: std::mutex m_; std::thread t_; };
class U { public: void go(int n) { std::lock_guard l(m_); t_ = std::thread([this, n] { std::lock_guard g(m_); n_ = n; }); } // expected-error {{the thread in 't_' uses 'this', and 'n_' is destroyed before it is joined [weavec-safe:escape]}}
  ~U() { if (t_.joinable()) t_.join(); }
  U() = default; U(const U &) = delete; U &operator=(const U &) = delete;
  std::thread take() { std::lock_guard l(m_); return std::exchange(t_, {}); } // expected-error {{what is returned may hold a borrow of 'this object', and its type 'std::thread' does not show it [weavec-safe:escape]}}
 private: std::mutex m_; std::thread t_; int n_ = 0; }; // order
class A { public: A() { f_ = std::async(std::launch::async, [this] { return n_; }); } // expected-error {{'this' is shared with the thread in 'f_', and 'members::A' is not safe to share [weavec-safe:thread-share]}}
  ~A() { if (f_.valid()) f_.wait(); }
  A(const A &) = delete; A &operator=(const A &) = delete;
  std::future<int> take() { return std::move(f_); } // expected-error {{'f_' is left moved when the function returns [weavec-safe:owner-moved]}}
  int get() { return f_.get(); }
  int get2() { std::future<int> f = std::move(f_); f_ = {}; return f.get(); }
 private: const int n_ = 4; std::future<int> f_; };
class G { public: std::future<int> get() { return p_.get_future(); } void set() { p_.set_value(2); }
 private: std::promise<int> p_; };
}
namespace stored {void g1(std::thread &x) { int n = 0; std::thread t([&n] { (void)n; }); x = std::move(t); } // expected-error {{a borrow of 'n' is stored in what 'operator=' keeps, which outlives it [weavec-safe:escape]}}
void g2(std::thread &x) { int n = 0; x = std::thread([&n] { (void)n; }); } // expected-error {{'n' is lent to a thread object that is kept where the rules stop following it [weavec-safe:escape]}} // expected-error {{a borrow of 'n' is stored in what 'operator=' keeps, which outlives it [weavec-safe:escape]}}
void g3(std::function<void()> &x) { int n = 0; x = [&n] { ++n; }; } // expected-error {{the lambda is kept by 'x' and captures 'n' by reference [weavec-safe:escape]}}
struct Q { int n = 0; void g4(std::function<void()> &x) { x = [this] { ++n; }; } }; // expected-error {{the lambda is kept by 'x' and captures 'this' [weavec-safe:escape]}}
struct R { const int n = 0; void g5(std::thread &x) { x = std::thread([this] { (void)n; }); } }; // expected-error {{'this' is kept by what 'operator=' keeps, and 'g5' only borrows it [weavec-safe:escape]}}
struct T { const int n = 0; void g6(std::thread &x) { std::thread t([this] { (void)n; }); x = std::move(t); } }; // expected-error {{'this' is kept by what 'operator=' keeps, and 'g6' only borrows it [weavec-safe:escape]}}
struct V { const int n = 0; void g7(std::thread &x) { std::thread t([this] { (void)n; }); x = std::exchange(t, {}); } }; // expected-error {{'this' is kept by what 'operator=' keeps, and 'g7' only borrows it [weavec-safe:escape]}}
struct X { const int n = 0; int m = 0; void h1(std::thread &x) { x = std::thread([&] { (void)m; }); } }; // expected-error {{'this' is shared with a thread, and 'stored::X' is not safe to share [weavec-safe:thread-share]}} // expected-error {{'this' is kept by what 'operator=' keeps, and 'h1' only borrows it [weavec-safe:escape]}}
void h2(std::thread &x, const X &a) { x = std::thread([&a] { (void)a.n; }); } // expected-error {{'a' is shared with a thread, and 'X' is not safe to share [weavec-safe:thread-share]}} // expected-error {{what 'operator=' keeps would keep a borrow of the parameter 'a', which is lent for the call only [weavec-safe:escape]}}
void h3(std::thread &x, const X &WEAVEC_ESCAPES a) { x = std::thread([&a] { (void)a.n; }); } // expected-error {{'a' is shared with a thread, and 'X' is not safe to share [weavec-safe:thread-share]}}
void h4(std::vector<std::thread> &x, const X &a) { x.emplace_back([&a] { (void)a.n; }); } // expected-error {{'a' is shared with a thread, and 'X' is not safe to share [weavec-safe:thread-share]}} // expected-error {{'x' would keep a borrow of the parameter 'a', which is lent for the call only [weavec-safe:escape]}}
void h5(std::vector<std::thread> &x, X a) { x.emplace_back([a] { (void)a.n; }); }
void h6(std::thread &x, const int &a) { x = std::thread([&a] { (void)a; }); } // expected-error {{'a' is shared with a thread, and 'int' is not safe to share [weavec-safe:thread-share]}} // expected-error {{what 'operator=' keeps would keep a borrow of the parameter 'a', which is lent for the call only [weavec-safe:escape]}}
struct Y { void set() { std::thread t([this] { run(); }); t_ = std::move(t); } ~Y() { if (t_.joinable()) t_.join(); } Y() = default; Y(const Y &) = delete; Y &operator=(const Y &) = delete; // expected-error {{'t_' is a thread member, used outside the constructor and the destructor of a class with no lock [weavec-safe:lock-held]}}
  void run() {} std::thread t_; }; // lock
}
namespace lambdas {void a() { std::vector<std::thread> w; { std::atomic<int> n = 0; w = [&] { std::vector<std::thread> x; x.emplace_back([&n] { ++n; }); return x; }(); } for (auto &t : w) t.join(); } // expected-error {{'w' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{'w' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{'t' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void b() { std::atomic<int> n = 0; std::vector<std::thread> w; w = [&] { std::vector<std::thread> x; x.emplace_back([&n] { ++n; }); return x; }(); for (auto &t : w) t.join(); }
void c() { std::atomic<int> n = 0; auto t = [&] { return std::thread([&n] { ++n; }); }(); t.detach(); } // expected-error {{the thread 't' is detached while it holds a reference to 'n' [weavec-safe:escape]}}
void d() { std::atomic<int> n = 0; auto t = [&] { return std::thread([&n] { ++n; }); }(); t.join(); }
std::thread e() { std::atomic<int> n = 0; return [&] { return std::thread([&n] { ++n; }); }(); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::thread f() { std::atomic<int> n = 0; auto t = [&] { return std::thread([&n] { ++n; }); }(); return t; } // expected-error {{a borrow of 'n' is stored in what 'thread' keeps, which outlives it [weavec-safe:escape]}} // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::thread g() { std::atomic<int> n = 0; std::thread t([&n] { ++n; }); return [&] { return std::move(t); }(); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
void h() { std::thread t; { std::atomic<int> n = 0; auto mk = [&] { return std::thread([&n] { ++n; }); }; t = mk(); } t.join(); } // expected-error {{'t' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void i() { std::thread t; { std::atomic<int> n = 0; auto mk = [&] { return std::thread([&n] { ++n; }); }; t = mk(); t.join(); } }
void j() { std::thread t; { auto mk = [&] { std::atomic<int> n = 0; return std::thread([&n] { ++n; }); }; t = mk(); } t.join(); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
void k(std::vector<std::thread> &o) { std::atomic<int> n = 0; auto mk = [&] { return std::thread([&n] { ++n; }); }; o.push_back(mk()); } // expected-error {{a borrow of 'n' is stored in 'o', which outlives it [weavec-safe:escape]}}
struct S { std::atomic<int> n = 0;
  std::thread l() { return [&] { return std::thread([this] { ++n; }); }(); } // expected-error {{what is returned may hold a borrow of 'this object', and its type 'std::thread' does not show it [weavec-safe:escape]}}
  std::thread m() { auto mk = [this] { return std::thread([this] { ++n; }); }; return mk(); } // expected-error {{what is returned may hold a borrow of 'this object', and its type 'std::thread' does not show it [weavec-safe:escape]}}
  void o() { auto mk = [this] { return std::thread([this] { ++n; }); }; mk().join(); }
  void p() { auto mk = [this] { return std::thread([this] { ++n; }); }; mk().detach(); } // expected-error {{the thread 'mk()' is detached while it holds a reference to 'this object' [weavec-safe:escape]}}
  void q() { std::thread([this] { ++n; }).detach(); } // expected-error {{the thread 'std::thread([this] { ++ this->n; })' is detached while it holds a reference to 'this object' [weavec-safe:escape]}}
  void r() { std::vector<std::thread> v; for (int i = 0; i < 3; ++i) v.push_back([this] { return std::thread([this] { ++n; }); }()); for (auto &t : v) t.join(); }
};
void s() { F f; { int x = 0; auto mk = [&] { return F([&x] { ++x; }); }; f = mk(); } f(); } // expected-error {{'f' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
void t(F &o) { int x = 0; auto mk = [&] { return F([&x] { ++x; }); }; o = mk(); } // expected-error {{'mk()' is kept by 'o' and holds a borrow of 'x' [weavec-safe:escape]}}
void u(std::vector<F> &o) { int x = 0; auto mk = [&] { return F([&x] { ++x; }); }; o.push_back(mk()); } // expected-error {{'mk()' is kept by 'o' and holds a borrow of 'x' [weavec-safe:escape]}}
void v(std::vector<F> &o) { int x = 0; o.push_back([&] { return F([&x] { ++x; }); }()); } // expected-error {{'[&] { return F([&x] { ++x; }); }()' is kept by 'o' and holds a borrow of 'x' [weavec-safe:escape]}}
void w(std::vector<F> &o, int &x) { o.push_back([&] { return F([&x] { ++x; }); }()); } // expected-error {{'[&] { return F([&x] { ++x; }); }()' is kept by 'o' and holds a borrow of 'x' [weavec-safe:escape]}}
void y(std::vector<F> &o, const std::string &x) { o.push_back([&] { return F([&x] { (void)x; }); }()); } // expected-error {{'[&] { return F([&x] { (void)x; }); }()' is kept by 'o' and holds a borrow of 'x' [weavec-safe:escape]}}
void z(std::vector<F> &o, const std::string &x) { auto mk = [&] { return F([&x] { (void)x; }); }; F f = mk(); o.push_back(f); } // expected-error {{'f' is kept by 'o' and holds a borrow of 'x' [weavec-safe:escape]}}
}
