// RFC 0046 amendment 47: what a local lent to threads owns may be used by all of
// them, if it is shareable; the owner itself may not be changed.
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <atomic>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <vector>
class Store {
public:
  int get() const {
    std::shared_lock lock(mutex_);
    return n_;
  }
  void put(int n) {
    std::unique_lock lock(mutex_);
    n_ = n;
  }

private:
  mutable std::shared_mutex mutex_;
  int n_ = 0;
};
struct Plain {
  int n = 0;
  void set(int x) { n = x; }
  int get() const { return n; }
};
struct Both {
  std::unique_ptr<Store> store;
  std::unique_ptr<Plain> plain;
};
void fill(Store &s);
void take(std::unique_ptr<Store> &s);
int ok1() {
  auto s = std::make_unique<Store>();
  std::jthread t([&] { s->put(2); });
  s->put(3);
  return s->get();
}
int ok2() {
  auto s = std::make_shared<Store>();
  std::jthread t([&] { s->put(2); }); // expected-error {{'s' is shared with a thread, and 'std::shared_ptr<Store>' is not safe to share [weavec-safe:thread-share]}}
  s->put(3);
  return s->get();
}
int ok3() {
  auto s = std::make_unique<Store>();
  std::jthread t([&] { fill(*s); });
  fill(*s);
  Store &r = *s;
  r.put(1);
  return s->get();
}
int ok4() {
  auto s = std::make_unique<std::atomic<int>>(0);
  std::jthread t([&] { ++*s; });
  s->fetch_add(1);
  *s = 3;
  return *s;
}
int ok5() {
  Both s{std::make_unique<Store>(), nullptr};
  std::jthread t([&] { s.store->put(2); });
  s.store->put(3);
  return s.store->get();
}
int ok6() {
  std::vector<std::unique_ptr<Store>> v;
  v.push_back(std::make_unique<Store>());
  std::jthread t([&] { v[0]->put(2); });
  v[0]->put(3);
  return v[0]->get();
}
int ok7() {
  std::vector<std::unique_ptr<Store>> v;
  v.push_back(std::make_unique<Store>());
  std::jthread t([&] {
    for (auto &s : v)
      s->put(2);
  });
  for (auto &s : v)
    s->put(3);
  return v[0]->get();
}
int ok8() {
  auto s = std::make_unique<Store>();
  std::vector<std::thread> t;
  for (int i = 0; i < 3; ++i)
    t.emplace_back([&, i] { s->put(i); });
  s->put(3);
  for (auto &x : t)
    x.join();
  return s->get();
}
int ok9() {
  Store a[2];
  std::jthread t([&] { a[0].put(2); });
  a[0].put(3);
  return a[1].get();
}
int no1() {
  auto s = std::make_unique<Store>();
  std::jthread t([&] { s->put(2); });
  s.reset(); // expected-error {{'s' is changed while the thread 't' reads it [weavec-safe:thread-lent]}}
  return 0;
}
int no2() {
  auto s = std::make_unique<Store>();
  std::jthread t([&] { s->put(2); });
  s = nullptr; // expected-error {{'s' is changed while the thread 't' reads it [weavec-safe:thread-lent]}}
  return 0;
}
int no3() {
  auto s = std::make_unique<Store>();
  std::jthread t([&] { s->put(2); });
  take(s); // expected-error {{'s' is changed while the thread 't' reads it [weavec-safe:thread-lent]}}
  return 0;
}
int no4() {
  auto s = std::make_unique<Plain>();
  std::jthread t([&] { s->set(2); });
  s->set(3); // expected-error {{'s' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  return s->get();
}
int no5() {
  auto s = std::make_unique<Plain>();
  std::jthread t([&] { (void)s->get(); });
  s->set(3); // expected-error {{'s' is changed while the thread 't' reads it [weavec-safe:thread-lent]}}
  return s->get();
}
int no6() {
  auto s = std::make_unique<Store>();
  std::jthread t([&] { s = std::make_unique<Store>(); });
  s->put(1); // expected-error {{'s' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  return s->get();
}
int no7() {
  std::vector<std::unique_ptr<Store>> v;
  v.push_back(std::make_unique<Store>());
  std::jthread t([&] { v[0]->put(2); });
  v.push_back(nullptr); // expected-error {{'v' is changed while the thread 't' reads it [weavec-safe:thread-lent]}}
  return v[0]->get();
}
int no8() {
  Both s{std::make_unique<Store>(), std::make_unique<Plain>()};
  std::jthread t([&] { s.store->put(2); });
  s.store.reset(); // expected-error {{'s' is changed while the thread 't' reads it [weavec-safe:thread-lent]}}
  return 0;
}
int no9() {
  Both s{std::make_unique<Store>(), std::make_unique<Plain>()};
  std::jthread t([&] { s.plain->set(2); });
  s.plain->set(3); // expected-error {{'s' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  return 0;
}
int ok10() {
  std::vector<int> v{1, 2};
  std::jthread t([&] { (void)v.size(); });
  int n = 0;
  for (auto &i : v)
    n += i;
  return n;
}
int no10() {
  std::vector<int> v{1, 2};
  std::jthread t([&] { (void)v.size(); });
  int n = 0;
  for (auto &i : v) // expected-error {{'v' is changed while the thread 't' reads it [weavec-safe:thread-lent]}}
    i += n;
  return n;
}
int no11() {
  auto s = std::make_unique<Plain>();
  std::jthread t([&] { (void)s->get(); });
  Plain &r = *s; // expected-error {{'s' is changed while the thread 't' reads it [weavec-safe:thread-lent]}}
  r.set(3);
  return s->get();
}
