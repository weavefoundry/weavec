// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 178: a call of a member function on the same object leaves
// a borrow into a member that its body does not change.
#include <weavec.h>

#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

struct Target {
  std::vector<std::string> deps;
  std::function<std::string(std::span<const std::string>)> make;
};
class Build {
  std::map<std::string, Target> targets_;
  std::map<std::string, std::string> done_;

public:
  const std::string &get(const std::string &name) WEAVEC_LIFETIMEBOUND {
    if (const auto it = done_.find(name); it != done_.end())
      return it->second;
    const auto t = targets_.find(name);
    if (t == targets_.end())
      return done_[name];
    std::vector<std::string> in;
    for (const auto &d : t->second.deps)
      in.push_back(get(d));
    std::string r = t->second.make(in);
    return done_.insert_or_assign(name, std::move(r)).first->second;
  }
  // Below another function.
  void all() {
    for (const auto &[name, target] : targets_)
      get(name);
  }
  // What was made may change.
  void again() {
    for (const auto &[name, text] : done_) // expected-error {{the loop over 'this->done_' continues after 'get' may have changed 'done_' [weavec-safe:stale-borrow]}}
      get(name); // expected-error {{'name' points into 'this object', which 'get' may change through 'this' [weavec-safe:call-alias]}}
  }
};

// The function adds to what it is given a borrow into.
class Grows {
  std::map<std::string, std::vector<std::string>> targets_;
  std::map<std::string, int> done_;

public:
  void get(const std::string &name) {
    targets_["last"].push_back(name);
    ++done_[name];
  }
  void all() {
    for (const auto &d : targets_["a"]) // expected-error {{the loop over 'this->targets_["a"]' continues after 'get' may have changed 'targets_' [weavec-safe:stale-borrow]}}
      get(d); // expected-error {{'d' points into 'this object', which 'get' may change through 'this' [weavec-safe:call-alias]}}
  }
};

// One that changes what it is given, which it may be reading from its object.
class Fills {
  std::vector<std::string> names_;
  std::size_t all_ = 0;

public:
  void put(std::string &name) {
    for (const auto &each : names_) {
      name += each;
      all_ += each.size();
    }
  }
  void all() {
    for (auto &d : names_)
      put(d); // expected-error {{'d', which 'put' may change, is a part of 'this' [weavec-safe:call-alias]}}
  }
};

// One that has the change made by another.
class Two {
  std::vector<std::string> names_;
  std::vector<std::string> seen_;
  void add(const std::string &name) { names_.push_back(name); }

public:
  void note(const std::string &name) {
    seen_.push_back(name);
    if (seen_.size() > 3)
      add(name);
  }
  void all() {
    for (const auto &d : names_) // expected-error {{the loop over 'this->names_' continues after 'note' may have changed 'names_' [weavec-safe:stale-borrow]}}
      note(d); // expected-error {{'d' points into 'this object', which 'note' may change through 'this' [weavec-safe:call-alias]}}
  }
};
