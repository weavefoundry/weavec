// RFC 0053, amendment 138: `weak_from_this()` gives an owner of the object, which
// points at no place in it: the object may keep it, whatever its members hold.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
struct Store {
  virtual ~Store() = default;
};
class Scheduler : public std::enable_shared_from_this<Scheduler> {
  struct State {
    std::unique_ptr<Store> store;
    std::weak_ptr<Scheduler> owner;
    int changes = 0;
    void change() { ++changes; }
  };
  std::deque<std::function<void()>> tasks_;
  State state_;
  std::vector<std::weak_ptr<Scheduler>> others_;
  std::string name_;
  std::string_view view_;

public:
  void begin() {
    state_.owner = weak_from_this();
    state_.change();
    others_.push_back(weak_from_this());
  }
  std::shared_ptr<Scheduler> self() { return shared_from_this(); }
  void keepsView() { view_ = name_; } // expected-error {{'this->view_' would point into 'name_', a part of the same object [weavec-safe:escape]}}
};
