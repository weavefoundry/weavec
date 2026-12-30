// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 248: a function that calls what it was given inside a
// lambda of its own keeps nothing of it, however deep; one that stores it
// there does.
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>
#include <weavec.h>
struct Keys { std::vector<int> v; };
struct Access { Keys &k; Access *outer; };
class Store {
  class Shard {
  public:
    template <class Use> auto with(Use &&use) { const std::lock_guard lock(mutex_); return use(keys_); }
  private:
    std::mutex mutex_; Keys keys_;
  };
  const std::vector<std::shared_ptr<Shard>> shards_;
  template <class Use> void next(std::vector<std::size_t> wanted, Access *outer, const Use &use) const {
    const std::size_t index = wanted.back();
    wanted.pop_back();
    const std::shared_ptr<Shard> shard = shards_[index];
    shard->with([&](Keys &keys) {
      Access access{keys, outer};
      if (wanted.empty()) use(access); else next(wanted, &access, use);
    });
  }
  template <class Use> void once(const Use &use) const {
    const std::shared_ptr<Shard> shard = shards_[0];
    shard->with([&](Keys &keys) { Access access{keys, nullptr}; use(access); });
  }
  template <class Use> void plain(int n, const Use &use) const { if (n == 0) { Keys k; Access access{k, nullptr}; use(access); } else plain(n - 1, use); }
  template <class Use> void deep(int n, const Use &use) const { auto f = [&](Keys &k) { Access access{k, nullptr}; if (n == 0) use(access); else deep(n - 1, use); }; Keys k; f(k); }
public:
  template <class Use> void with_all(const Use &use) const { next({1, 2}, nullptr, use); }
  template <class Use> void with_one(const Use &use) const { once(use); }
  template <class Use> void with_plain(const Use &use) const { plain(3, use); }
  template <class Use> void with_deep(const Use &use) const { deep(3, use); }
};
int a(const Store &s) { int n = 0; const auto use = [&](Access &a) { n += (int)a.k.v.size(); }; s.with_all(use); return n; }
int b(const Store &s) { int n = 0; const auto use = [&](Access &a) { n += (int)a.k.v.size(); }; s.with_one(use); return n; }
int c(const Store &s) { int n = 0; const auto use = [&](Access &a) { n += (int)a.k.v.size(); }; s.with_plain(use); return n; }
int d(const Store &s) { int n = 0; const auto use = [&](Access &a) { n += (int)a.k.v.size(); }; s.with_deep(use); return n; }
using Fn = std::function<void()>;
template <class F> void k1(std::vector<Fn> &all, const F &f) { auto g = [&] { all.push_back(f); }; g(); }
template <class F> void k2(std::vector<Fn> &all, F &&f) { auto g = [&] { all.push_back(std::forward<F>(f)); }; g(); }
template <class F> void k4(std::vector<Fn> &all, const F &f) { std::invoke([&] { all.emplace_back(f); }); }
template <class F> void k5(std::vector<Fn> &all, const F &f) { std::invoke([&](auto &v) { v.push_back(f); }, all); }
template <class T> void run(T &&t) { t(); }
template <class F> void k6(std::vector<Fn> &all, const F &f) { run([&] { all.push_back(f); }); }
template <class F> void k7(std::vector<Fn> &all, const F &f) { auto g = [&](std::vector<Fn> &v) { v.push_back(f); }; g(all); }
void e1(std::vector<Fn> &all) { int n = 0; k1(all, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'k1' keeps and captures 'n' by reference [weavec-safe:escape]}} // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void e2(std::vector<Fn> &all) { int n = 0; k2(all, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'k2' keeps and captures 'n' by reference [weavec-safe:escape]}} // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void e4(std::vector<Fn> &all) { int n = 0; k4(all, [&n] { ++n; }); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void e5(std::vector<Fn> &all) { int n = 0; k5(all, [&n] { ++n; }); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void e6(std::vector<Fn> &all) { int n = 0; k6(all, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'k6' keeps and captures 'n' by reference [weavec-safe:escape]}} // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
void e7(std::vector<Fn> &all) { int n = 0; k7(all, [&n] { ++n; }); } // expected-error {{a borrow of 'n' is stored in 'all', which outlives it [weavec-safe:escape]}}
struct Out { std::vector<Fn> &fs; };
template <class F> void k8(Out o, const F &f) { auto g = [&] { f(o); }; g(); }
void e8(std::vector<Fn> &all) { int n = 0; k8(Out{all}, [&n](Out o) { o.fs.push_back([&n] { ++n; }); }); } // expected-error {{the lambda is kept by 'o.fs' and captures 'n' by reference [weavec-safe:escape]}}
void e9(std::vector<Fn> &all) { int n = 0; k8(Out{all}, [&n](Out &o) { n += (int)o.fs.size(); }); }
