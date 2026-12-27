// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

// RFC 0053, amendments 124 and 125: what a member function returns in a type
// that hides it. A smart pointer to a base class that owns an object made from
// what `*this` refers to borrows it, and callers see that only if the function
// says so.

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <weavec.h>

class Evaluator {
public:
  virtual ~Evaluator() = default;
  virtual std::size_t eval() const = 0;
};
struct Scope {
  std::vector<std::string> names;
};
class Names final : public Evaluator {
public:
  explicit Names(const Scope &scope) : scope_(scope) {}
  std::size_t eval() const override { return scope_.names.size(); }

private:
  const Scope &scope_;
};
class Five final : public Evaluator {
public:
  std::size_t eval() const override { return 5; }
};

class Binder {
public:
  explicit Binder(const Scope &scope) : scope_(scope) {}
  std::unique_ptr<Evaluator> operator()() const { return std::make_unique<Names>(scope_); } // expected-error {{what is returned holds a borrow of what 'scope_' refers to, which its type 'std::unique_ptr<Evaluator>' does not show [weavec-safe:escape]}}
  std::unique_ptr<Evaluator> make() const { return std::make_unique<Names>(scope_); } // expected-error {{what is returned holds a borrow of what 'scope_' refers to, which its type 'std::unique_ptr<Evaluator>' does not show [weavec-safe:escape]}}
  std::unique_ptr<Evaluator> said() const [[clang::lifetimebound]] { return std::make_unique<Names>(scope_); }
  std::unique_ptr<Evaluator> five() const { return std::make_unique<Five>(); }

private:
  const Scope &scope_;
};
std::size_t after() {
  std::unique_ptr<Evaluator> made;
  {
    Scope scope;
    made = Binder(scope).said();
  }
  return made->eval(); // expected-error {{'made' points into 'scope', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

// A call operator is as any other function.
struct Counts {
  std::unique_ptr<Evaluator> operator()(int n) const { return n == 0 ? nullptr : std::make_unique<Five>(); }
};
std::unique_ptr<Evaluator> count(const Counts &counts) { return counts(1); }

// What a function of the object's own returns is what it reached: a table of
// the catalog, and nothing in the planner.
class WEAVEC_ALIASED Table {
public:
  int rows() const { return rows_; }
  const std::vector<int> &data() const { return data_; }

private:
  int rows_ = 0;
  std::vector<int> data_;
};
class Operator {
public:
  virtual ~Operator() = default;
  virtual int next() = 0;
};
class Scan final : public Operator {
public:
  explicit Scan(const Table &table) : table_(&table) {}
  int next() override { return table_->rows(); }

private:
  const Table *table_;
};
class Values final : public Operator {
public:
  explicit Values(const std::vector<int> &values) : values_(values) {}
  int next() override { return values_.at(0); }

private:
  const std::vector<int> &values_;
};
class Catalog {
public:
  Table &table(const std::string &name) { return *tables_.at(name); }
  std::unique_ptr<Operator> scan(const std::string &name) { return std::make_unique<Scan>(table(name)); }
  std::unique_ptr<Operator> values(const std::string &name) { return std::make_unique<Values>(table(name).data()); } // expected-error {{what is returned holds a borrow of 'tables_', which its type 'std::unique_ptr<Operator>' does not show [weavec-safe:escape]}}

private:
  std::map<std::string, std::unique_ptr<Table>> tables_;
};
class Planner {
public:
  explicit Planner(Catalog &catalog) : catalog_(catalog) {}
  void plan(const std::string &name) { root_ = std::make_unique<Scan>(table(name)); }
  std::unique_ptr<Operator> direct(const std::string &name) { return std::make_unique<Scan>(catalog_.table(name)); }
  std::unique_ptr<Operator> take() { return std::exchange(root_, nullptr); }

private:
  const Table &table(const std::string &name) { return catalog_.table(name); }
  Catalog &catalog_;
  std::unique_ptr<Operator> root_;
};
class Own {
public:
  void plan(const std::string &name) { root_ = std::make_unique<Names>(scope(name)); } // expected-error {{'this->root_' would point into 'scopes_', a part of the same object [weavec-safe:escape]}}

private:
  const Scope &scope(const std::string &name) { return scopes_.at(name); }
  std::map<std::string, Scope> scopes_;
  std::unique_ptr<Evaluator> root_;
};

// RFC 0068, amendment 2: a table that an owner holds in a block outlives every
// reference to it. One in the object's own bytes does not.
std::unique_ptr<Operator> of_catalog(Catalog &catalog) { return std::make_unique<Scan>(catalog.table("a")); }
class Inside {
public:
  Table &table() { return table_; }
  Table &elsewhere();

private:
  Table table_;
};
std::unique_ptr<Operator> of_inside(Inside &inside) {
  return std::make_unique<Scan>(inside.table()); // expected-error {{the address of 'inside' is kept by 'make_unique', and 'of_inside' only borrows it [weavec-safe:escape]}} expected-error {{what is returned holds a borrow of 'inside.table_', which its type 'std::unique_ptr<Operator>' does not show [weavec-safe:escape]}}
}
std::unique_ptr<Operator> of_elsewhere(Inside &inside) {
  return std::make_unique<Scan>(inside.elsewhere()); // expected-error {{the address of 'inside' is kept by 'make_unique', and 'of_elsewhere' only borrows it [weavec-safe:escape]}}
}
std::unique_ptr<Operator> of_local() {
  Inside inside;
  return std::make_unique<Scan>(inside.elsewhere()); // expected-error {{the value holds a borrow of 'inside' and is returned [weavec-safe:escape]}}
}

// Amendment 125: a parameter marked WEAVEC_ESCAPES may be kept in what is
// returned; what it owns may not.
std::unique_ptr<Operator> kept(const Table &WEAVEC_ESCAPES table) { return std::make_unique<Scan>(table); }
std::unique_ptr<Operator> lent(const Table &table) { return std::make_unique<Scan>(table); } // expected-error {{what is returned holds a borrow of 'table', which its type 'std::unique_ptr<Operator>' does not show [weavec-safe:escape]}}
std::unique_ptr<Operator> below(const Table &WEAVEC_ESCAPES table) { return std::make_unique<Values>(table.data()); } // expected-error {{what is returned holds a borrow of 'table.data_', which its type 'std::unique_ptr<Operator>' does not show [weavec-safe:escape]}}

// A parameter taken by value, moved into what keeps it, is not kept by the
// cast.
struct WEAVEC_ALIASED Index {
  int column = 0;
};
void keep(Index &&WEAVEC_ESCAPES index);
void keep_place(Index &WEAVEC_ESCAPES index);
class Indexes {
public:
  void add(Index index) { indexes_.push_back(std::move(index)); }

private:
  std::vector<Index> indexes_;
};
void given(Index index) { keep(std::move(index)); } // expected-error {{the address of 'index', a parameter taken by value, is kept by 'keep' [weavec-safe:escape]}}
void placed(Index index) { keep_place(index); } // expected-error {{the address of 'index', a parameter taken by value, is kept by 'keep_place' [weavec-safe:escape]}}

// `[[clang::lifetimebound]]` on a member function says that what it returns
// borrows its object, whatever the type shows; a body that is not here may
// mean the object itself.
class Source {
public:
  explicit Source(const Scope &scope) : scope_(scope) {}
  std::unique_ptr<Evaluator> open() const [[clang::lifetimebound]];

private:
  const Scope &scope_;
};
std::size_t opened(const Scope &scope) {
  std::unique_ptr<Evaluator> made;
  {
    Source source(scope);
    made = source.open();
  }
  return made->eval(); // expected-error {{'made' points into 'source', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
