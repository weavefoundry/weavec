// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 176: what a callable keeps as a view that writes
// nothing it does not change, so that a walk that calls itself may list the
// views it is given; and RFC 0053, amendment 22: a copy of an object whose type
// contains itself changes it no more than any other copy.
#include <weavec.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

using Deps = std::map<std::string, std::vector<std::string>, std::less<>>;
void use(std::string_view text);

// A walk that calls itself through a `std::function`, and lists views.
void order(const Deps &deps) {
  std::vector<std::string_view> out;
  std::map<std::string_view, int> state;
  const std::function<bool(std::string_view)> visit =
      [&](std::string_view name) -> bool {
    int &at = state[name];
    if (at == 1)
      return false;
    at = 1;
    if (const auto it = deps.find(name); it != deps.end())
      for (const std::string &next : it->second)
        if (!visit(next))
          return false;
    state[name] = 2;
    out.push_back(name);
    return true;
  };
  for (const auto &[name, after] : deps)
    if (!visit(name))
      return;
  for (const std::string_view name : out)
    use(name);
}

class Graph {
  Deps deps;

public:
  std::vector<std::string_view> order() const WEAVEC_LIFETIMEBOUND {
    std::vector<std::string_view> out;
    const std::function<void(std::string_view)> visit =
        [&](std::string_view name) {
          if (const auto it = deps.find(name); it != deps.end())
            for (const std::string &next : it->second)
              visit(next);
          out.push_back(name);
        };
    for (const auto &[name, after] : deps)
      visit(name);
    return out;
  }
};

// Its text changes after all.
void changes(Deps &deps) {
  std::vector<std::string_view> out;
  const auto visit = [&](std::string_view name) {
    out.push_back(name);
    deps.clear();
  };
  for (const auto &[name, after] : deps) // expected-error {{the loop over 'deps' continues after the call of 'visit', which changes 'deps' [weavec-safe:stale-borrow]}}
    visit(name); // expected-error {{'visit' was taken from 'deps' before the call of 'visit', which changes 'deps' [weavec-safe:stale-borrow]}} // expected-error {{'visit' may change 'deps', which is passed with it [weavec-safe:call-alias]}}
}
void changesByItself(Deps &deps) {
  std::vector<std::string_view> out;
  const std::function<void(std::string_view)> visit =
      [&](std::string_view name) {
        if (const auto it = deps.find(name); it != deps.end())
          for (const std::string &next : it->second) // expected-error {{the loop over 'it->second' continues after the call of 'visit', which changes 'deps' [weavec-safe:stale-borrow]}}
            visit(next); // expected-error {{'visit' was taken from 'deps' before the call of 'visit', which changes 'deps' [weavec-safe:stale-borrow]}} // expected-error {{'visit' may change 'deps', which is passed with it [weavec-safe:call-alias]}}
        out.push_back(name); // expected-error {{'out' was taken from 'deps' before the call of 'visit', which changes 'deps' [weavec-safe:stale-borrow]}}
        deps.erase("a");
      };
  visit("a");
}
void afterwards(std::string text) {
  std::vector<std::string_view> out;
  const std::function<void(std::string_view)> visit =
      [&](std::string_view name) { out.push_back(name); };
  visit(text);
  text += "more";
  use(out.front()); // expected-error {{'out' points into 'text', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
}
// What it lists may be changed through the list.
void changesListed(std::vector<std::string> &all) {
  std::vector<std::string *> out;
  const auto visit = [&](std::string &one) {
    out.push_back(&one);
    for (std::string *each : out)
      each->clear();
  };
  for (std::string &one : all) {
    const std::string_view text = one;
    visit(one); // expected-error {{'visit' was taken from 'all' before the call to 'operator()', which may change what 'all' owns [weavec-safe:stale-borrow]}} // expected-error {{'visit' points into 'all', which 'operator()' may change through 'one' [weavec-safe:call-alias]}}
    use(text); // expected-error {{'text' was taken from 'all' before the call to 'operator()', which may change what 'all' owns [weavec-safe:stale-borrow]}}
  }
}
void writesListed(std::vector<std::vector<int>> &all) {
  std::vector<std::reference_wrapper<std::vector<int>>> out;
  const auto visit = [&](std::vector<int> &one) {
    out.push_back(one);
    out.front().get().clear();
  };
  const int &first = all[0][0];
  visit(all[0]);
  use(std::to_string(first)); // expected-error {{'first' was taken from 'all' before the call to 'operator()', which may change what 'all' owns [weavec-safe:stale-borrow]}}
}

void clearsListed(std::vector<std::string> &all) {
  std::vector<std::string *> out;
  const auto add = [&](std::string &one) { out.push_back(&one); };
  const std::function<void()> clear = [&] {
    for (std::string *each : out)
      each->clear(); // expected-error {{'each' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
  };
  add(all[0]);
  const std::string_view text = all[0];
  clear();
  use(text);
}
struct Node {
  std::string name;
};
void clearsOwned(const std::vector<std::unique_ptr<Node>> &all) {
  std::vector<Node *> out;
  const auto add = [&](const std::vector<std::unique_ptr<Node>> &from) {
    for (const auto &each : from)
      out.push_back(each.get()); // expected-error {{'each' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  };
  const auto clear = [&] {
    for (Node *each : out)
      each->name.clear(); // expected-error {{'each->name' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
  };
  add(all);
  const std::string_view text = all[0]->name;
  clear();
  use(text); // expected-error {{'text' was taken from 'all' before the call of 'clear', which changes 'all' [weavec-safe:stale-borrow]}}
}

// A copy of what a shared object owns.
struct Scope;
struct Function {
  std::vector<std::string> names;
  std::shared_ptr<Scope> scope;
  std::vector<Function> inner;
};
struct Value {
  std::variant<long, std::string, Function> value;
};
struct Scope {
  std::map<std::string, Value, std::less<>> names;
};
std::optional<Value> find(const std::shared_ptr<Scope> &in,
                          std::string_view name) {
  if (const auto it = in->names.find(name); it != in->names.end())
    return it->second;
  return std::nullopt;
}
void copies(const std::shared_ptr<Scope> &in, std::vector<Value> &out) {
  out.emplace_back(in->names.at("x"));
}
std::unique_ptr<Value> makes(const std::shared_ptr<Scope> &in) {
  return std::make_unique<Value>(in->names.at("x"));
}

// A class that takes what the copied object owns.
struct Taken {
  std::vector<Taken> inner;
  std::vector<int> numbers;
  Taken() = default;
  Taken(const Taken &) = default;
  Taken(Taken &other) : numbers(std::exchange(other.numbers, {})) {}
};
struct Shared {
  Taken taken;
};
void takes(const std::shared_ptr<Shared> &in, std::vector<Taken> &out) {
  out.emplace_back(in->taken); // expected-error {{'in->taken' is reached through a 'std::shared_ptr', and 'emplace_back' may change what it owns [weavec-safe:owner-path]}}
}
