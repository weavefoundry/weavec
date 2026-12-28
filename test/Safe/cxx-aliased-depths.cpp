// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0068, amendment 9: a borrow into what an object owns is ended by a change
// of an object of a WEAVEC_ALIASED class only if it may be in one: not if the
// nearest that the object owns is deeper than the borrow is.
#include <weavec.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

struct Value;
struct WEAVEC_ALIASED Scope {
  std::map<std::string, std::shared_ptr<const Value>> names;
  std::vector<std::string> notes;
  std::shared_ptr<Scope> outer;
};
struct Function {
  std::vector<std::string> parameters;
  std::shared_ptr<Scope> scope;
};
struct Value {
  std::variant<long, std::vector<Value>, Function> value;
};
void use(const std::string &text);

// What the values of a call own is in their own blocks: the scopes that they
// share are deeper.
void parameters(std::vector<Value> values, std::shared_ptr<Scope> scope) {
  const Function &function = std::get<Function>(values[0].value);
  scope->outer = nullptr;
  use(function.parameters[0]);
}
void oneOfThem(std::vector<Function> all, std::shared_ptr<Scope> scope) {
  const std::string &first = all[0].parameters[0];
  scope->names.clear();
  use(first);
}
void rows(std::vector<std::vector<Function>> all,
          std::shared_ptr<Scope> scope) {
  const Function &function = all[0][0];
  scope->outer = nullptr;
  use(function.parameters[0]);
}

// What the scopes own is not.
void noteOf(std::vector<Function> all, std::shared_ptr<Scope> scope) {
  const std::string &first = all[0].scope->notes[0];
  scope->notes.clear();
  use(first); // expected-error {{'first' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
void outerNote(std::vector<Function> all, std::shared_ptr<Scope> scope) {
  const std::string &first = all[0].scope->outer->notes[0];
  scope->notes.clear();
  use(first); // expected-error {{'first' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
void inValues(std::vector<Value> values, std::shared_ptr<Scope> scope) {
  const std::string &first =
      std::get<Function>(values[0].value).scope->notes[0];
  scope->notes.clear();
  use(first); // expected-error {{'first' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
void owned(std::vector<std::unique_ptr<Scope>> all, Scope &scope) {
  const std::string &first = all[0]->notes[0];
  scope.notes.clear();
  use(first); // expected-error {{'first' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
struct Holder {
  std::vector<int> numbers;
  Scope scope;
};
void inside(std::vector<Holder> all, Scope &scope) {
  const std::string &first = all[0].scope.notes[0];
  scope.notes.clear();
  use(first); // expected-error {{'first' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
void maybe(std::optional<Scope> one, Scope &scope) {
  const std::string &first = one->notes[0];
  scope.notes.clear();
  use(first); // expected-error {{'first' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}

// A function whose body is not here says that its result is of the table, not
// how deep in it; one whose body is here says it.
class Table {
  std::vector<Function> all;

public:
  const std::string &find(int id) const WEAVEC_LIFETIMEBOUND;
  const std::string &note() const WEAVEC_LIFETIMEBOUND {
    return all[0].scope->notes[0];
  }
  const std::string &parameter() const WEAVEC_LIFETIMEBOUND {
    return all[0].parameters[0];
  }
};
class Names {
  std::map<int, std::vector<std::string>> all;

public:
  const std::string &find(int id) const WEAVEC_LIFETIMEBOUND;
};
void found(Table table, std::shared_ptr<Scope> scope) {
  const std::string &first = table.find(1);
  scope->notes.clear();
  use(first); // expected-error {{'first' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
void noteFound(const Table &table, std::shared_ptr<Scope> scope) {
  const std::string &first = table.note();
  scope->notes.clear();
  use(first); // expected-error {{'first' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
void parameterFound(const Table &table, std::shared_ptr<Scope> scope) {
  const std::string &first = table.parameter();
  scope->notes.clear();
  use(first);
}
void nameFound(const Names &names, std::shared_ptr<Scope> scope) {
  const std::string &first = names.find(1);
  scope->notes.clear();
  use(first);
}
const std::string &firstNote(const std::vector<Function> &all
                                 WEAVEC_LIFETIMEBOUND) {
  return all[0].scope->notes[0];
}
void byFunction(const std::vector<Function> &all,
                std::shared_ptr<Scope> scope) {
  const std::string &first = firstNote(all);
  scope->notes.clear();
  use(first); // expected-error {{'first' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}

// What a callable holds, or an object of a derived class, no one says.
struct Bound {
  std::vector<std::string> parameters;
  std::vector<std::shared_ptr<const std::function<void()>>> calls;
};
void besideCalls(std::vector<Bound> all, std::shared_ptr<Scope> scope) {
  const std::string &first = all[0].parameters[0];
  scope->notes.clear();
  use(first);
}
