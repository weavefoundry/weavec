// RFC 0046 §2 (amendment): a part `std::get` or `std::get_if` gives access to
// is read through a `const` path if what is done with it only reads; and a
// member that locks itself is changed through any path (RFC 0047 §5.2, W).
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <variant>
#include <vector>

struct Expr {
  std::variant<std::string, double> node;
  std::tuple<int, std::string> pair;
};
struct Tree {
  std::unique_ptr<Expr> left;
};
std::size_t length(const Tree &tree) {
  const auto &name = std::get<std::string>(tree.left->node);
  const std::string &second = std::get<1>(tree.left->pair);
  if (const auto *text = std::get_if<std::string>(&tree.left->node))
    return text->size();
  return name.size() + second.size() +
         std::get<std::string>(tree.left->node).size();
}

class Locked {
public:
  void add(std::string text) {
    const std::lock_guard lock(mutex_);
    items_.push_back(std::move(text));
  }

private:
  std::mutex mutex_;
  std::vector<std::string> items_;
};
struct Env {
  struct {
    Locked names;
  } scope;
  std::vector<std::string> plain;
  std::shared_ptr<Env> parent;
};
void add(const std::shared_ptr<Env> &env) {
  env->scope.names.add("a");
  env->parent->scope.names.add("b");
}

// The neighbors.
void write(const Tree &tree) {
  std::get<std::string>(tree.left->node) = "a"; // expected-error {{'tree.left' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
}
void bind(const Tree &tree) {
  auto &name = std::get<1>(tree.left->pair); // expected-error {{'tree.left' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  name = "a";
}
void through(const Tree &tree) {
  *std::get_if<std::string>(&tree.left->node) = "a"; // expected-error {{'tree.left' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
}
void unlocked(const std::shared_ptr<Env> &env) {
  env->plain.push_back("a"); // expected-error {{'env->plain' is reached through a 'std::shared_ptr', and 'push_back' may change what it owns [weavec-safe:owner-path]}}
}
