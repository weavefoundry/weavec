// RFC 0053, amendment 270: a callable with a share of an object that has a
// lock, or is of an abstract class that threads may share, reaches it by
// calls of its own.
//
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics

#include <functional>
#include <memory>
#include <mutex>
#include <weavec.h>
class E1 {
public:
  virtual ~E1() = default;
  virtual void Schedule(std::function<void()> WEAVEC_SENDS job) = 0;
};
class E2 {
public:
  virtual ~E2() = default;
  virtual void Schedule(std::function<void()> WEAVEC_SENDS job);
  mutable std::mutex m;
};
class E3 {
public:
  void Schedule(std::function<void()> WEAVEC_SENDS job);
  mutable std::mutex m;
};
void s1(const std::shared_ptr<E1> &env) {
  env->Schedule([env] { env->Schedule([] {}); });
}
void s2(const std::shared_ptr<E2> &env) {
  env->Schedule([env] { env->Schedule([] {}); });
}
void s3(const std::shared_ptr<E3> &env) {
  env->Schedule([env] { env->Schedule([] {}); });
}
