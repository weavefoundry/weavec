// RFC 0053 amendment 132: what a function returns from a callback that it is
// given holds a borrow only if the callback's body makes one that does.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <weavec.h>

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
struct Node {
  virtual ~Node() = default;
};
struct Leaf final : Node {
  std::size_t size = 0;
};
struct Names final : Node {
  explicit Names(std::string &from WEAVEC_LIFETIMEBOUND) : of(from) {}
  std::string &of;
};
struct Edited {
  std::size_t size = 0;
  std::shared_ptr<Node> right;
};
class Tree {
  std::shared_ptr<Node> root_ = std::make_shared<Leaf>();
  std::shared_ptr<Node> kept_;
  template <class F>
  static Edited each(const F &f) {
    return f(1);
  }
  void grow(Edited edited) { root_ = std::move(edited.right); }

public:
  void insert(const std::size_t &at) {
    grow(each([&](std::size_t i) -> Edited {
      return {at + i, std::make_shared<Leaf>()};
    }));
  }
};
template <class F>
static Edited run(const F &f) {
  return f(1); // expected-error {{what is returned holds a borrow of 'f', which its type 'Edited' does not show [weavec-safe:escape]}}
}
Edited borrowed() {
  std::string text = "x";
  return run([&](std::size_t i) -> Edited {
    return {i, std::make_shared<Names>(text)};
  });
}
static std::shared_ptr<Node> pass(std::shared_ptr<Node> node) {
  return node;
}
std::shared_ptr<Node> passed() {
  std::string text = "x";
  return pass(std::make_shared<Names>(text)); // expected-error {{'pass(std::make_shared<Names>(text))' holds a borrow of 'text' and is returned [weavec-safe:escape]}}
}
static std::shared_ptr<Node> stored(const Edited &from) {
  return from.right;
}
std::shared_ptr<Node> copied() {
  std::string text = "x";
  const Edited edited{1, std::make_shared<Names>(text)};
  return stored(edited); // expected-error {{'stored(edited)' holds a borrow of 'text' and is returned [weavec-safe:escape]}}
}
