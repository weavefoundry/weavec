// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 147: a view of what an object owns is not stored in memory
// that the object only refers to.
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

void use(std::string_view);
using Views = std::vector<std::string_view>;

// A member function stores a view of what the object owns in what the object
// only refers to: that lives on when the object ends, and no caller sees it.
struct Feeder {
  std::string text;
  Views *sink;
  void feed() {
    sink->push_back(text); // expected-error {{'this->sink' would keep a borrow of 'text', which the same object owns and callers do not see kept [weavec-safe:escape]}}
  }
};
struct ByReference {
  std::string text;
  Views &sink;
  void feed() {
    sink.push_back(text); // expected-error {{'this->sink' would keep a borrow of 'text', which the same object owns and callers do not see kept [weavec-safe:escape]}}
  }
};
struct ToOut {
  std::vector<int> numbers;
  std::span<int> *out;
  void feed() {
    *out = numbers; // expected-error {{'*this->out' would keep a borrow of 'numbers', which the same object owns and callers do not see kept [weavec-safe:escape]}}
  }
};
struct Context {
  std::map<std::string, std::string_view> names;
  std::string_view last;
};
struct WithContext {
  std::string text;
  Context *context;
  void feed() {
    context->last = text; // expected-error {{'this->context->last' would keep a borrow of 'text', which the same object owns and callers do not see kept [weavec-safe:escape]}}
  }
};
struct WithShared {
  std::string text;
  std::shared_ptr<Context> context;
  void feed() {
    context->last = text; // expected-error {{'this->context->last' would point into 'text', a part of the same object [weavec-safe:escape]}}
  }
};
struct Finally {
  std::string text;
  Views *sink;
  ~Finally() {
    sink->push_back(text); // expected-error {{'this->sink' would keep a borrow of 'text', which the same object owns and callers do not see kept [weavec-safe:escape]}}
  }
};
struct ByLambda {
  std::string text;
  Views *sink;
  void feed() {
    auto store = [this] { sink->push_back(text); };
    store(); // expected-error {{'this->sink' would keep a borrow of 'text', which the same object owns and callers do not see kept [weavec-safe:escape]}}
  }
};
struct Hooked {
  std::vector<std::function<void()>> *hooks;
  std::string name;
  void add() {
    hooks->push_back([this] { use(name); }); // expected-error {{the lambda is kept by 'this->hooks' and captures 'this' [weavec-safe:escape]}} // expected-error {{'this->hooks' is reached through a pointer kept in memory, and 'push_back' may change what it owns [weavec-safe:owner-path]}}
  }
};
struct Node {
  std::string name;
  Node *parent;
  Views children;
  void add() {
    parent->children.push_back(name); // expected-error {{'this->parent->children' would keep a borrow of 'name', which the same object owns and callers do not see kept [weavec-safe:escape]}} // expected-error {{'this->parent->children' is reached through a pointer kept in memory, and 'push_back' may change what it owns [weavec-safe:owner-path]}}
  }
};

// So does a function, with an object that it is given.
void feed(Feeder &feeder) {
  std::string_view text = feeder.text;
  feeder.sink->push_back(text.substr(1)); // expected-error {{'feeder.sink' would keep a borrow of 'feeder.text', which the same object owns and callers do not see kept [weavec-safe:escape]}}
}

// What the object holds as a view goes on: the caller answers for it.
struct Splitter {
  std::string_view text;
  Views *sink;
  void split() { sink->push_back(text.substr(1)); }
};
// A reference is marked in memory: it reads its own block (RFC 0058).
struct Pointers {
  std::vector<int> numbers;
  std::vector<const int *> *sink;
  void feed() { sink->push_back(numbers.data()); }
};
// Where the function is given the place, its callers see the borrow.
struct Given {
  std::string text;
  void feed(Views &sink) { sink.push_back(text); }
};
void given() {
  Views views;
  Given given{"abc"};
  given.feed(views);
  use(views[0]);
}
void givenLate() {
  Views views;
  {
    Given given{"abc"};
    given.feed(views);
  }
  use(views[0]); // expected-error {{'views' points into 'given', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
