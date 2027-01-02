// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 217: a shared pointer to an object with a reference or a
// view in it holds that borrow, wherever a callable with one is kept.
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <weavec.h>
namespace w111 {
class Sched {
public:
  using Work = std::function<void()>;
  void post(Work WEAVEC_SENDS w) { std::lock_guard l(m_); q_.push_back(std::move(w)); }
  void name(std::string s) { std::lock_guard l(m_); names_.push_back(std::move(s)); }
private:
  std::mutex m_;
  std::vector<std::string> names_;
  std::vector<Work> q_;
};
class Task : public std::enable_shared_from_this<Task> {
public:
  explicit Task(Sched &s WEAVEC_LIFETIMEBOUND) : s_(s) {}
  void run() const { s_.name("x"); }
  void other(Sched &t) { t.post([self = shared_from_this()] { self->run(); }); } // expected-error {{'self' is a borrow, copied into a callable handed to a WEAVEC_SENDS parameter [weavec-safe:thread-send]}}
  void thread() { std::thread([self = shared_from_this()] { self->run(); }).detach(); } // expected-error {{the thread 'std::thread([self = this->shared_from...' is detached while it holds a reference to 'this object' [weavec-safe:escape]}}
private:
  Sched &s_;
};
void local(Sched &t) {
  Sched s;
  auto task = std::make_shared<Task>(s);
  task->other(t);
}
void local2(Sched &t) {
  Sched s;
  auto task = std::make_shared<Task>(s);
  t.post([task] { task->run(); }); // expected-error {{'task' is a borrow, copied into a callable handed to a WEAVEC_SENDS parameter [weavec-safe:thread-send]}} // expected-error {{a borrow of 's' is stored in what 'post' keeps, which outlives it [weavec-safe:escape]}}
}
} // namespace w111
namespace w112 {
using Work = std::function<void()>;
struct Sched {
  void post(Work w) { q_.push_back(std::move(w)); }
  std::vector<Work> q_;
  std::vector<std::string> names_;
};
struct Names { std::vector<std::string> all; };
class Task : public std::enable_shared_from_this<Task> {
public:
  explicit Task(Names &s WEAVEC_LIFETIMEBOUND) : s_(s) {}
  void run() const { s_.all.push_back("x"); }
  void other(Sched &t) { t.post([self = shared_from_this()] { self->run(); }); } // expected-error {{the lambda is kept by what 'post' keeps and captures 'self', which holds a borrow [weavec-safe:escape]}}
  void out(std::vector<Work> &t) { t.push_back([self = shared_from_this()] { self->run(); }); } // expected-error {{the lambda is kept by 't' and captures 'self', which holds a borrow [weavec-safe:escape]}}
  void ptrs(std::vector<std::shared_ptr<Task>> &t) { t.push_back(shared_from_this()); }
  void copy(std::vector<Task> &t) { t.push_back(*this); }
  std::shared_ptr<Task> me() { return shared_from_this(); }
  Work work() { return [self = shared_from_this()] { self->run(); }; } // expected-error {{the callable that is returned captures 'this object' by reference, and its type does not show it [weavec-safe:escape]}}
private:
  Names &s_;
};
void l1(Sched &t) {
  Names s;
  auto task = std::make_shared<Task>(s);
  task->other(t);
}
void l2(std::vector<Work> &t) {
  Names s;
  auto task = std::make_shared<Task>(s);
  task->out(t); // expected-error {{'task' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
}
void l3(std::vector<std::shared_ptr<Task>> &t) {
  Names s;
  auto task = std::make_shared<Task>(s);
  task->ptrs(t); // expected-error {{a borrow of 's' is stored in 't', which outlives it [weavec-safe:escape]}}
}
void l4(std::vector<Task> &t) {
  Names s;
  auto task = std::make_shared<Task>(s);
  task->copy(t); // expected-error {{a borrow of 's' is stored in 't', which outlives it [weavec-safe:escape]}}
}
std::shared_ptr<Task> l5() {
  Names s;
  auto task = std::make_shared<Task>(s);
  return task->me(); // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
Work l6() {
  Names s;
  auto task = std::make_shared<Task>(s);
  return task->work();
}
} // namespace w112
namespace w113 {
using Work = std::function<void()>;
struct Sched {
  void post(Work w) { q_.push_back(std::move(w)); }
  std::vector<Work> q_;
};
struct Names { std::vector<std::string> all; };
class V {
public:
  explicit V(std::string_view v WEAVEC_LIFETIMEBOUND) : v_(v) {}
  void a(Sched &t) { t.post([v = v_] { std::string s(v); }); } // expected-error {{the lambda is kept by what 'post' keeps and captures 'v', which holds a borrow [weavec-safe:escape]}}
  void b(Sched &t) { V c = *this; t.post([c] { std::string s(c.v_); }); } // expected-error {{the lambda is kept by what 'post' keeps and captures 'c', which holds a borrow [weavec-safe:escape]}}
  void c(Sched &t) { t.post([self = *this] { std::string s(self.v_); }); } // expected-error {{the lambda is kept by what 'post' keeps and captures 'self', which holds a borrow [weavec-safe:escape]}}
  void d(Sched &t) { auto s = std::make_shared<V>(*this); t.post([s] { std::string x(s->v_); }); } // expected-error {{the lambda is kept by what 'post' keeps and captures 's', which holds a borrow [weavec-safe:escape]}}
  void e(Sched &t) { auto s = v_; t.post([s] { std::string x(s); }); } // expected-error {{the lambda is kept by what 'post' keeps and captures 's', which holds a borrow [weavec-safe:escape]}}
private:
  std::string_view v_;
};
class R {
public:
  explicit R(Names &v WEAVEC_LIFETIMEBOUND) : v_(v) {}
  void a(Sched &t) { t.post([&v = v_] { v.all.push_back("x"); }); } // expected-error {{the lambda is kept by what 'post' keeps and captures 'v' by reference [weavec-safe:escape]}}
  void c(Sched &t) { t.post([self = *this] { self.v_.all.push_back("x"); }); } // expected-error {{the lambda is kept by what 'post' keeps and captures 'self', which holds a borrow [weavec-safe:escape]}}
  void d(Sched &t) { auto s = std::make_shared<R>(*this); t.post([s] { s->v_.all.clear(); }); } // expected-error {{the lambda is kept by what 'post' keeps and captures 's', which holds a borrow [weavec-safe:escape]}} // expected-error {{'s->v_.all' is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
private:
  Names &v_;
};
static void f1(Sched &t, std::shared_ptr<R> r) { t.post([r] { (void)r; }); } // expected-error {{the lambda is kept by what 'post' keeps and captures 'r', which holds a borrow [weavec-safe:escape]}}
static void f2(Sched &t, const std::shared_ptr<R> &r) { t.post([r] { (void)r; }); } // expected-error {{the lambda is kept by what 'post' keeps and captures 'r', which holds a borrow [weavec-safe:escape]}}
static void f3(Sched &t, R r) { t.post([r] { (void)r; }); } // expected-error {{the lambda is kept by what 'post' keeps and captures 'r', which holds a borrow [weavec-safe:escape]}}
static void f4(std::vector<Work> &t, const std::shared_ptr<R> &r) { t.push_back([r] { (void)r; }); } // expected-error {{the lambda is kept by 't' and captures 'r', which holds a borrow [weavec-safe:escape]}}
} // namespace w113
