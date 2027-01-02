// RFC 0053, amendment 106: a struct with a reference to 'const' to a
// polymorphic object changes nothing by itself. What it is given to may call
// the object, which changes what it was made from.
// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -Xclang -verify %s
#include <memory>
#include <ranges>
#include <span>
#include <vector>

struct Range {
  int from = 0, to = 0;
  int size() const { return to - from; }
};
int use(const Range &range);

class Source {
public:
  virtual bool read(int at) const = 0;
  virtual ~Source() = default;
};
class Erases final : public Source {
public:
  explicit Erases(std::vector<Range> &all) : all_(all) {}
  bool read(int) const override {
    all_.clear();
    return true;
  }

private:
  std::vector<Range> &all_;
};

struct Context {
  const Source &cells;
  std::span<const Range> args;
};

int evaluate(const Context &context);
bool any(const Context &context, const Range &range);
static int count(const Context &context) {
  return static_cast<int>(context.args.size());
}

// The callee knows nothing of what its parameter's object was made from.
int inside(const Context &c) {
  const Range &first = c.args[0];
  (void)c.cells.read(1);
  return use(first);
}

int kept(std::vector<Range> &all) {
  const Erases e(all);
  const Context c{e, {}};
  const Range &first = all[0];
  (void)evaluate(c); // expected-note {{called here; take 'first' again after the call, or make the object from what is 'const'}}
  return use(first); // expected-error {{'first' points into 'all', and the call to 'evaluate' may call an object that 'c' refers to, made from 'all' [weavec-safe:stale-borrow]}} expected-note {{'weavec explain stale-borrow c++'}}
}

int in_a_lambda(std::vector<Range> &all) {
  const Erases e(all);
  const Context c{e, {}};
  const Range &first = all[0];
  int sum = 0;
  for (const int i : std::views::iota(0, 3) |
                         std::views::filter(
                             [&c](int at) { return c.cells.read(at); })) // expected-note@-1 {{called here}}
    sum += i + use(first); // expected-error {{'first' was taken from 'all' before the call of the lambda, which changes 'all'}}
  return sum;
}

int in_one_struct(std::vector<Range> &all) {
  const Erases e(all);
  return evaluate(Context{e, all}); // expected-error {{'Context{e, all}' points into 'all', which an object that 'Context{e, all}' refers to may change when 'evaluate' calls it [weavec-safe:call-alias]}} expected-note {{pass a copy of what is read; or make the object from a reference to 'const'}}
}

bool beside(std::vector<Range> &all) {
  const Erases e(all);
  const Context c{e, {}};
  return any(c, all[0]); // expected-error {{'all[0]' points into 'all', which an object that 'c' refers to may change when 'any' calls it}} expected-note {{pass a copy}}
}

int within(std::vector<Range> &all) {
  struct Outer {
    Context inner;
    int depth;
  };
  const Erases e(all);
  const Context c{e, {}};
  const Outer o{c, 1};
  const Range &first = all[0];
  (void)evaluate(o.inner); // expected-note {{called here}}
  return use(first); // expected-error {{'first' points into 'all', and the call to 'evaluate' may call an object that 'o.inner' refers to, made from 'all'}}
}

// Correct: nothing that the function reads is what the object changes, no
// function calls the object, or the caller made none.
int apart(std::vector<Range> &all, const std::vector<Range> &others) {
  const Erases e(all);
  const Context c{e, others};
  const Range &first = others[0];
  return evaluate(c) + use(first);
}
int counted(std::vector<Range> &all) {
  const Erases e(all);
  const Context c{e, all};
  const Range &first = all[0];
  const auto size = [&c] { return static_cast<int>(c.args.size()); };
  return count(c) + size() + use(first);
}
int passed_on(const Source &source, const std::vector<Range> &all) {
  const Range &first = all[0];
  return evaluate(Context{source, all}) + use(first);
}
