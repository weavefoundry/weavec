// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 215: a callback that is given to an object with a lock may
// lead to that object: it takes the lock again where it uses it. (Not of a class
// with two locks, or one whose lock may be taken twice.)
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
namespace w114 {
using Work = std::function<void()>;
class Bus {
public:
  void each(const Work &w) {
    std::vector<std::string> names;
    { std::lock_guard l(m_); names = names_; }
    for (const std::string &name : names) if (!name.empty()) w();
  }
  void name(std::string s) { std::lock_guard l(m_); names_.push_back(std::move(s)); }
private:
  std::mutex m_;
  std::vector<std::string> names_;
};
class Plain {
public:
  void each(const Work &w) { for (std::string &s : names_) { w(); s += "x"; } }
  void name(std::string s) { names_.push_back(std::move(s)); }
private:
  std::vector<std::string> names_;
};
// (Two locks: which one guards what a caller cannot say.)
class Two {
public:
  void each(const Work &w) { for (std::string &s : names) { w(); s += "x"; } }
  void name(std::string s) { names.push_back(std::move(s)); }
  std::mutex a, b;
  std::vector<std::string> names;
};
class OfBus : public std::enable_shared_from_this<OfBus> {
public:
  explicit OfBus(Bus &b WEAVEC_LIFETIMEBOUND) : b_(b) {}
  void say() { b_.name("x"); }
  void all() { b_.each([self = shared_from_this()] { self->say(); }); }
  void mine() { b_.each([this] { say(); }); }
private:
  Bus &b_;
};
class OfPlain : public std::enable_shared_from_this<OfPlain> {
public:
  explicit OfPlain(Plain &b WEAVEC_LIFETIMEBOUND) : b_(b) {}
  void say() { b_.name("x"); }
  void all() { b_.each([self = shared_from_this()] { self->say(); }); } // expected-error {{what '[self = this->shared_from_this()] { s...' holds points into 'b_', which 'each' may change through 'this->b_' [weavec-safe:call-alias]}}
  void mine() { b_.each([this] { say(); }); } // expected-error {{the lambda may change 'b_', which is passed with it [weavec-safe:call-alias]}}
private:
  Plain &b_;
};
class OfTwo : public std::enable_shared_from_this<OfTwo> {
public:
  explicit OfTwo(Two &b WEAVEC_LIFETIMEBOUND) : b_(b) {}
  void say() { b_.name("x"); }
  void all() { b_.each([self = shared_from_this()] { self->say(); }); } // expected-error {{what '[self = this->shared_from_this()] { s...' holds points into 'b_', which 'each' may change through 'this->b_' [weavec-safe:call-alias]}}
private:
  Two &b_;
};
void f1(Bus &b) { b.each([&b] { b.name("x"); }); }
void f2(Plain &b) { b.each([&b] { b.name("x"); }); } // expected-error {{the lambda may change 'b.names_', which is passed with it [weavec-safe:call-alias]}}
void f3(Two &b) { b.each([&b] { b.name("x"); }); } // expected-error {{the lambda may change 'b.names', which is passed with it [weavec-safe:call-alias]}}
class Owns {
public:
  void a() { b_.each([this] { b_.name("x"); }); }
  void b() { o_->each([this] { o_.reset(); }); } // expected-error {{the lambda may change 'o_', which is passed with it [weavec-safe:call-alias]}}
  void c() { p_->each([this] { p_.reset(); }); } // expected-error {{the lambda may change 'p_', which is passed with it [weavec-safe:call-alias]}}
  void d() { b_.each([this] { for (std::string &s : all_) s += "x"; }); }
private:
  Bus b_;
  std::optional<Bus> o_;
  std::unique_ptr<Bus> p_;
  std::vector<std::string> all_;
};
void f4(std::unique_ptr<Bus> b) { b->each([&b] { b.reset(); }); } // expected-error {{the lambda may change 'b', which is passed with it [weavec-safe:call-alias]}}
void f5(std::shared_ptr<Bus> b) { b->each([&b] { b.reset(); }); } // expected-error {{the lambda may change 'b', which is passed with it [weavec-safe:call-alias]}}
void f6(std::vector<std::string> &names, Bus &b) {
  for (std::string &s : names) { b.each([&names] { names.clear(); }); s += "x"; } // expected-error {{the loop over 'names' continues after the call to 'each', which may call the lambda, which changes 'names' [weavec-safe:stale-borrow]}} // expected-error {{'s' was taken from 'names' before the call to 'each', which may call the lambda, which changes 'names' [weavec-safe:stale-borrow]}}
}
} // namespace w114
namespace w115 {
using Work = std::function<void()>;
class Rec {
public:
  void each(const Work &w) { std::lock_guard l(m_); for (std::string &s : names_) { w(); s += "x"; } } // expected-error {{the loop over 'this->names_' continues after the call to 'operator()', which may lock again what 'l' locks and change it [weavec-safe:stale-borrow]}} // expected-error {{'s' points into what 'l' guards, and the call to 'operator()' may lock it again and change it [weavec-safe:stale-borrow]}}
  void name(std::string s) { std::lock_guard l(m_); names_.push_back(std::move(s)); }
private:
  std::recursive_mutex m_;
  std::vector<std::string> names_;
};
struct User { Rec *r; void say() const { r->name("x"); } };
void f1(Rec &b) { b.each([&b] { b.name("x"); }); }
void f2(Rec &b, std::shared_ptr<User> u) { b.each([u] { u->say(); }); }
class A : public std::enable_shared_from_this<A> {
public:
  explicit A(Rec &b WEAVEC_LIFETIMEBOUND) : b_(b) {}
  void say() const { b_.name("x"); }
  void all() { b_.each([self = shared_from_this()] { self->say(); }); } // expected-error {{what '[self = this->shared_from_this()] { s...' holds points into 'b_', which 'each' may change through 'this->b_' [weavec-safe:call-alias]}}
  Rec &b_;
};
} // namespace w115
