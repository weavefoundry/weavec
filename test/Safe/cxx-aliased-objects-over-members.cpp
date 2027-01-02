// RFC 0068, amendment 15: objects made over aliased ones that members refer
// to, and those that borrow more than such an object.
//
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <memory>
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
struct Plain {
  std::vector<int> v;
};
template <class T> class Count final : public Task {
public:
  explicit Count(std::shared_ptr<const T> t) : table_(std::move(t)) {}
  bool Run() override { return table_ == nullptr; }

private:
  const std::shared_ptr<const T> table_;
};
template <class T> class Ref final : public Task {
public:
  explicit Ref(const std::shared_ptr<T> &t WEAVEC_LIFETIMEBOUND) : table_(t) {}
  bool Run() override { return table_ == nullptr; }

private:
  const std::shared_ptr<T> &table_;
};
template <class T> class Deref final : public Task {
public:
  explicit Deref(const T &t WEAVEC_LIFETIMEBOUND) : table_(t) {}
  bool Run() override { return &table_ == nullptr; }

private:
  const T &table_;
};
struct List {
  std::shared_ptr<Table> t;
  std::shared_ptr<Plain> p;
  std::unique_ptr<Table> u;
  std::unique_ptr<Task> f4() const { return std::make_unique<Count<Table>>(t); }
  std::unique_ptr<Task> f5() const { return std::make_unique<Count<Plain>>(p); }
  // expected-error@+1 {{what is returned holds a borrow of what 't' refers to, which its type 'std::unique_ptr<Task>' does not show [weavec-safe:escape]}}
  std::unique_ptr<Task> f6() const { return std::make_unique<Ref<Table>>(t); }
  // expected-error@+1 {{what is returned holds a borrow of 'p', which its type 'std::unique_ptr<Task>' does not show [weavec-safe:escape]}}
  std::unique_ptr<Task> f7() const { return std::make_unique<Ref<Plain>>(p); }
  std::unique_ptr<Task> f8() const {
    // (Which of the two, the library's `make_unique` decides.)
    // expected-error-re@+1 {{what is returned holds a borrow of {{(what 't' refers to|'t')}}, which its type 'std::unique_ptr<Task>' does not show [weavec-safe:escape]}}
    return std::make_unique<Deref<Table>>(*t);
  }
  std::unique_ptr<Task> f9() const {
    // expected-error@+1 {{what is returned holds a borrow of 'p', which its type 'std::unique_ptr<Task>' does not show [weavec-safe:escape]}}
    return std::make_unique<Deref<Plain>>(*p);
  }
  std::unique_ptr<Task> f10() const {
    // expected-error@+1 {{what is returned holds a borrow of 'u', which its type 'std::unique_ptr<Task>' does not show [weavec-safe:escape]}}
    return std::make_unique<Deref<Table>>(*u);
  }
};
#include <string>
#include <string_view>
struct TableN {
  std::string name;
  std::vector<std::unique_ptr<Node>> nodes;
};
class NameOf final : public Task {
public:
  explicit NameOf(const std::shared_ptr<TableN> &t WEAVEC_LIFETIMEBOUND)
      : name(t->name) {}
  bool Run() override { return name.empty(); }

private:
  std::string_view name;
};
struct List2 {
  std::shared_ptr<TableN> t;
  // expected-error@+1 {{what is returned holds a borrow of what 't' refers to, which its type 'std::unique_ptr<Task>' does not show [weavec-safe:escape]}}
  std::unique_ptr<Task> g1() const { return std::make_unique<NameOf>(t); }
  std::unique_ptr<Task> g2() const {
    auto x = t;
    // expected-error@+1 {{what is returned holds a borrow of what 't' refers to, which its type 'std::unique_ptr<Task>' does not show [weavec-safe:escape]}}
    return std::make_unique<NameOf>(x);
  }
};
std::unique_ptr<Task> g3(const std::shared_ptr<TableN> &t) {
  // expected-error@+1 {{what is returned holds a borrow of 't', which its type 'std::unique_ptr<Task>' does not show [weavec-safe:escape]}}
  return std::make_unique<NameOf>(t);
}
std::unique_ptr<Task> g4(std::shared_ptr<TableN> t) {
  // expected-error@+1 {{what is returned holds a borrow of 't', which its type 'std::unique_ptr<Task>' does not show [weavec-safe:escape]}}
  return std::make_unique<NameOf>(t);
}
std::unique_ptr<Task> g5(std::shared_ptr<TableN> t) {
  return std::make_unique<Count<TableN>>(t);
}
struct Refs {
  std::vector<Node *> all;
};
class Keeps final : public Task {
public:
  explicit Keeps(Refs r) : r_(std::move(r)) {}
  bool Run() override { return r_.all.empty(); }

private:
  Refs r_;
};
std::unique_ptr<Task> g6() {
  Node n;
  Refs r;
  r.all.push_back(&n);
  // expected-error@+1 {{'std::make_unique<Keeps>(r)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
  return std::make_unique<Keeps>(r);
}
std::unique_ptr<Task> g7(Refs r) { return std::make_unique<Keeps>(r); }
std::unique_ptr<Task> g8(Refs r) {
  return std::make_unique<Keeps>(std::move(r));
}
