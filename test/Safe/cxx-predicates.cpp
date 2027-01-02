// RFC 0053, amendment 77: a predicate or a comparator an algorithm asks is kept
// by nothing: not by the range, nor by the iterator the algorithm returns. A
// callable that std::fill copies into a table of them is.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
struct Node {
  std::string name;
  std::string_view kind;
  Node *parent = nullptr;
  std::vector<std::unique_ptr<Node>> children;
  std::vector<std::string_view> tags;
  std::vector<std::function<bool(int)>> checks;

  bool remove(std::string_view which) {
    return std::erase_if(children, [&](const auto &c) { return c->name == which; }) > 0;
  }
  void removeLocal() {
    std::string which = "x";
    std::string_view view = which;
    std::erase_if(children, [&](const auto &c) { return c->name == which; });
    std::erase_if(tags, [view](auto &tag) { return tag == view; });
    std::erase_if(tags, [&](std::string_view tag) { return tag == view; });
  }
  void removeOld(int least) {
    std::string which = "x";
    children.erase(std::remove_if(children.begin(), children.end(), [&](const auto &c) { return c->name == which; }), children.end());
    tags.erase(std::remove_if(tags.begin(), tags.end(), [&](auto tag) { return tag == which; }), tags.end());
    std::erase_if(checks, [&](auto &check) { return check(least); });
  }
  void sortBy() {
    std::string last = "x";
    std::sort(children.begin(), children.end(), [&](const auto &a, const auto &b) { return a->name + last < b->name; });
    std::ranges::sort(tags, [&](auto a, auto b) { return a.size() + last.size() < b.size(); });
  }
  void findFirst() {
    std::string which = "x";
    auto it = std::find_if(children.begin(), children.end(), [&](const auto &c) { return c->name == which; });
    if (it != children.end())
      children.erase(it);
  }
  void allow() {
    std::fill(checks.begin(), checks.end(), [](int n) { return n > 1; });
  }

  void replace() {
    std::string with = "x";
    std::replace_if(tags.begin(), tags.end(), [&](auto tag) { return tag == with; }, with); // expected-error {{a borrow of 'with' is stored in 'this->tags.begin()', which outlives it [weavec-safe:escape]}}
  }
  void generate() {
    std::string with = "x";
    std::generate(tags.begin(), tags.end(), [&] { return std::string_view(with); }); // expected-error {{a borrow of 'with' is stored in 'this->tags.begin()', which outlives it [weavec-safe:escape]}}
  }
  void count() {
    int n = 0;
    std::fill(checks.begin(), checks.end(), [&](int) { return ++n > 1; }); // expected-error {{the lambda is kept by 'this->checks.begin()' and captures 'n' by reference [weavec-safe:escape]}}
  }
  void countSome() {
    int n = 0;
    std::fill_n(checks.begin(), 2, [&](int) { return ++n > 1; }); // expected-error {{the lambda is kept by 'this->checks.begin()' and captures 'n' by reference [weavec-safe:escape]}}
  }
  void countAll() {
    int n = 0;
    std::ranges::fill(checks, [&](int) { return ++n > 1; }); // expected-error {{the lambda is kept by 'this->checks' and captures 'n' by reference [weavec-safe:escape]}}
  }
  void countMade() {
    int n = 0;
    std::generate(checks.begin(), checks.end(), [&] { return [&n](int) { return ++n > 1; }; }); // expected-error {{a borrow of 'n' is stored in 'this->checks.begin()', which outlives it [weavec-safe:escape]}}
  }
  void compare(std::string_view with) {
    std::fill(checks.begin(), checks.end(), [with](int n) { return n > (int)with.size(); }); // expected-error {{the lambda is kept by 'this->checks.begin()' and captures 'with', which holds a borrow [weavec-safe:escape]}}
  }
};
