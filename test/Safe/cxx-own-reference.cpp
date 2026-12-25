// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// REQUIRES: cxx20-library
//
// RFC 0053 amendment 82: a member with a reference to the object it is a part
// of would change the object behind the borrows of its own functions.
#include <memory>
#include <vector>

class Game;
struct Rule {
  Game &game;
  void apply();
};
struct Link {
  Game *game;
};

class Game {
public:
  Game() { rules_.push_back(Rule{*this}); } // expected-error {{'this->rules_' would hold a reference to the object it is a part of [weavec-safe:escape]}}
  void add() {
    rules_.push_back(Rule{*this}); // expected-error {{'this->rules_' would hold a reference to the object it is a part of [weavec-safe:escape]}}
    rules_.emplace_back(*this); // expected-error {{'this->rules_' would hold a reference to the object it is a part of [weavec-safe:escape]}}
    only_ = std::make_unique<Rule>(*this); // expected-error {{'this->only_' would hold a reference to the object it is a part of [weavec-safe:escape]}}
    links_.emplace_back(this); // expected-error {{'this' is kept by 'this->links_', and 'add' only borrows it [weavec-safe:escape]}}
  }
  int first() {
    int &first = items_[0];
    rules_[0].apply();
    return first;
  }
  void clear() { items_.clear(); }
  // One that is made for the call is a borrow the function follows.
  int now() {
    Rule rule{*this};
    rule.apply();
    return static_cast<int>(items_.size());
  }

private:
  std::vector<int> items_;
  std::vector<Rule> rules_;
  std::unique_ptr<Rule> only_;
  std::vector<Link> links_;
};
void Rule::apply() { game.clear(); }

// An object of another class may refer to it, and be kept beside it.
struct Reader {
  const std::vector<int> &from;
};
class Table {
public:
  explicit Table(const std::vector<int> &from) { readers_.push_back({from}); }

private:
  std::vector<Reader> readers_;
};

// A callable given to a member's call is lent to it.
struct Cache {
  std::vector<const int *> index;
  std::vector<int> values;
  template <class Load> int get(Load &&load) {
    values.push_back(load());
    return values.back();
  }
};
class Store {
public:
  int open() {
    return cache_.get([this] { return ++loads_; });
  }

private:
  Cache cache_;
  int loads_ = 0;
};
