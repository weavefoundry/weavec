// RUN: %weavec_cxx %cxx_threads -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify %s
//
// RFC 0046 amendment 53: what is read under a shared lock may lead to an object that
// it can change; the error says which, and what helps.
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <vector>
class Shape {
public:
  virtual ~Shape() = default;
  virtual void grow() {}
};
class Circle final : public Shape {
  std::vector<int> radii;
};
template <class Owned> class Scene {
public:
  const Shape &shape(std::size_t i) const { return *shapes_[i]; }

private:
  std::vector<std::unique_ptr<Owned>> shapes_;
};
template <class Owned> void draw(const Scene<Owned> &scene);
class Changing {
public:
  void look() const {
    const std::shared_lock lock(mutex_);
    // expected-error@+4 {{'scene_' is read under a shared lock on 'mutex_', and a 'const' use of it may still change an object of 'Circle' [weavec-safe:lock-held]}}
    // expected-note@+3 {{'Circle' is derived from 'Shape', and a 'const' owner of a 'Shape' may call its functions that are not 'const': own a 'const Shape', give 'Circle' a 'std::mutex' member, or hold an exclusive guard}}
    // expected-note@+2 0+ {{fix}}
    // expected-note@+1 0+ {{explains this rule}}
    draw(scene_);
  }

private:
  mutable std::shared_mutex mutex_;
  Scene<Shape> scene_;
};
class Reading {
public:
  void look() const {
    const std::shared_lock lock(mutex_);
    draw(scene_);
  }

private:
  mutable std::shared_mutex mutex_;
  Scene<const Shape> scene_;
};
class Pool {
public:
  explicit Pool(unsigned count) : count_(count) {
    for (unsigned i = 0; i < count; ++i)
      threads_.emplace_back([] {});
  }
  std::size_t size() const {
    // expected-error@+4 {{'threads_' is a thread member, used outside the constructor and the destructor of a class with no lock [weavec-safe:lock-held]}}
    // expected-note@+3 {{a thread that has the object may ask while the constructor still starts others: keep the answer (how many there are) in a 'const' member that the constructor sets first}}
    // expected-note@+2 0+ {{fix}}
    // expected-note@+1 0+ {{explains this rule}}
    return threads_.size();
  }
  unsigned count() const { return count_; }

private:
  const unsigned count_;
  std::vector<std::jthread> threads_;
};
