// RFC 0046 amendment 39: a capture by copy of a reference is a copy of what it
// names, which a callable handed to a WEAVEC_SENDS parameter owns; the notes
// say which member needs no lock when it is const.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <weavec.h>

using Job = std::packaged_task<void()>;
class Pool {
public:
  void post(Job WEAVEC_SENDS w);
};
void use(const std::string &s);
void ok1(Pool &p, const std::string &s) {
  p.post(Job([s] { use(s); }));
}
void ok2(Pool &p, std::string &s) {
  p.post(Job([s] { use(s); }));
}
void ok3(Pool &p, const std::vector<std::string> &v) {
  for (const auto &s : v)
    p.post(Job([s] { use(s); }));
}
void ok4(Pool &p, std::vector<std::string> &v) {
  for (auto &s : v)
    p.post(Job([s = std::move(s)] { use(s); }));
}
class L {
public:
  void go(const std::string &s);
  void run(const std::string &s) {
    std::lock_guard l(m);
    v.push_back(s);
  }

private:
  Pool *const p;
  std::mutex m;
  std::vector<std::string> v;
};
void ok5(Pool &p, std::shared_ptr<L> l, const std::string &s) {
  p.post(Job([l, s] { l->run(s); }));
}
class M : public std::enable_shared_from_this<M> {
public:
  void go(const std::string &s) {
    p->post(Job([self = shared_from_this(), s] { self->run(s); }));
  }
  void run(const std::string &s) {
    std::lock_guard l(m);
    v.push_back(s);
  }

private:
  Pool *const p;
  std::mutex m;
  std::vector<std::string> v;
};
class N : public std::enable_shared_from_this<N> {
public:
  void ok6(const std::string &s) {
    std::lock_guard l(m);
    p->post(Job([self = shared_from_this(), s] { self->run(s); }));
  }
  void run(const std::string &s) {
    std::lock_guard l(m);
    v.push_back(s);
  }

private:
  Pool *p;
  std::mutex m;
  std::vector<std::string> v;
};
class O : public std::enable_shared_from_this<O> {
public:
  void no7(const std::string &s) {
    p->post(Job([self = shared_from_this(), s] { self->run(s); })); // expected-error {{'p' is used without a lock on 'm' [weavec-safe:lock-held]}}
  }
  void run(const std::string &s) {
    std::lock_guard l(m);
    v.push_back(s);
  }

private:
  Pool *p;
  std::mutex m;
  std::vector<std::string> v;
};
