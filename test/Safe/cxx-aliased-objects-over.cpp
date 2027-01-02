// RFC 0068, amendment 15: an object made over a shared graph of aliased
// objects is no view of the pointer that it was made from.
//
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <memory>
#include <string_view>
#include <vector>
#include <weavec.h>
struct Task {
  virtual ~Task() = default;
  virtual bool Run() = 0;
};
class WEAVEC_ALIASED Node {
public:
  Node *next = nullptr;
};
struct Table {
  std::vector<std::unique_ptr<Node>> nodes;
};
struct Bad {
  std::string_view text;
};
template <class T> class Count final : public Task {
public:
  explicit Count(std::shared_ptr<const T> t) : table_(std::move(t)) {}
  bool Run() override { return table_ == nullptr; }

private:
  const std::shared_ptr<const T> table_;
};
std::unique_ptr<Task> f1(std::shared_ptr<const Table> table) {
  return std::make_unique<Count<Table>>(std::move(table));
}
std::unique_ptr<Task> f2(std::shared_ptr<const Bad> table) {
  // expected-error@+1 {{what is returned holds a borrow of 'table', which its type 'std::unique_ptr<Task>' does not show [weavec-safe:escape]}}
  return std::make_unique<Count<Bad>>(std::move(table));
}
std::unique_ptr<Task> f3(const std::shared_ptr<const Table> &table) {
  return std::make_unique<Count<Table>>(table);
}
struct List {
  std::shared_ptr<Table> t;
  std::unique_ptr<Task> f4() const { return std::make_unique<Count<Table>>(t); }
  void f5(std::vector<std::unique_ptr<Task>> *out) const {
    out->push_back(std::make_unique<Count<Table>>(t));
  }
};
class WN final : public Task {
public:
  explicit WN(const Node *n WEAVEC_LIFETIMEBOUND) : n(n) {}
  bool Run() override { return n->next; }

private:
  const Node *n;
};
// expected-error@+1 {{what is returned holds a borrow of 'n', which its type 'std::unique_ptr<Task>' does not show [weavec-safe:escape]}}
std::unique_ptr<Task> f6(const Node *n) { return std::make_unique<WN>(n); }
std::unique_ptr<Task> f7() {
  Node n;
  // expected-error@+1 {{'std::make_unique<WN>(&n)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
  return std::make_unique<WN>(&n);
}
