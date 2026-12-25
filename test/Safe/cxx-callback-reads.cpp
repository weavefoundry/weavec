// RFC 0053 amendment 95: a callback may look into the object it is passed
// beside: only a borrow it holds from before the call can be ended by what the
// callee changes.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct T {
  std::vector<std::string> v;
  std::size_t size() const { return v.size(); }
  template <class F> void each(F &&f) {
    for (auto &s : v)
      f(s);
  }
  template <class F> void grow(F &&f) {
    v.push_back("a");
    f(v.back());
  }
  template <class F> void both(F &&f) {
    auto &s = v[0];
    v.push_back("a");
    f(s);
  }
};
std::size_t ok1(T &t) {
  std::size_t n = 0;
  t.each([&](std::string &s) { n += t.size(); });
  return n;
}
std::size_t ok2() {
  T t;
  std::size_t n = 0;
  t.grow([&](std::string &s) { n += t.size(); });
  return n;
}
std::size_t ok3(T &t) {
  std::size_t n = 0;
  t.grow([&](std::string &s) { n += t.v.size(); });
  return n;
}
std::size_t no4(T &t) {
  std::size_t n = 0;
  std::string &f = t.v[0];
  t.grow([&](std::string &s) { n += f.size(); }); // expected-error {{'[&](std::string &s) { n += f.size(); }' points into 't', which 'grow' may change through 't' [weavec-safe:call-alias]}}
  return n;
}
std::size_t no5(T &t) {
  std::size_t n = 0;
  auto it = t.v.begin();
  t.grow([&, it](std::string &s) { n += it->size(); }); // expected-error {{'[&, it](std::string &s) { n += it->si...' points into 't', which 'grow' may change through 't' [weavec-safe:call-alias]}}
  return n;
}
std::size_t no6(T &t) {
  std::size_t n = 0;
  auto it = t.v.begin();
  t.grow([&](std::string &s) { n += it->size(); }); // expected-error {{'[&](std::string &s) { n += it->size(); }' points into 't', which 'grow' may change through 't' [weavec-safe:call-alias]}}
  return n;
}
std::size_t no7() {
  T t;
  std::size_t n = 0;
  auto f = [&t, x = std::string_view(t.v[0])](std::string &s) {
    return x.size();
  };
  t.grow(f); // expected-error {{'f' points into 't', which 'grow' may change through 't' [weavec-safe:call-alias]}}
  return n;
}
struct U {
  std::vector<std::string> v;
  void run(const std::function<void(const std::string &)> &f);
  std::size_t size() const { return v.size(); }
  void go() {
    run([this](const std::string &s) { n += v.size(); });
  }
  std::size_t n = 0;
};
std::size_t ok8(U &t) {
  std::size_t n = 0;
  t.run([&](const std::string &s) { n += t.size(); });
  return n;
}
std::size_t no9(U &t) {
  std::size_t n = 0;
  std::string &f = t.v[0];
  t.run([&](const std::string &s) { n += f.size(); }); // expected-error {{'[&](const std::string &s) { n += f.si...' points into 't', which 'run' may change through 't' [weavec-safe:call-alias]}}
  return n;
}
std::size_t no10(U &t) {
  std::size_t n = 0;
  std::string *f = &t.v[0];
  t.run([&](const std::string &s) { n += f->size(); }); // expected-error {{'[&](const std::string &s) { n += f->s...' points into 't', which 'run' may change through 't' [weavec-safe:call-alias]}}
  return n;
}
int no12(std::vector<int> &v) {
  auto it = v.begin();
  auto f = [&](std::vector<int> &x) {
    x.clear();
    return *it;
  };
  return f(v); // expected-error {{'f' points into 'v', which 'operator()' may change through 'v' [weavec-safe:call-alias]}}
}
