// RFC 0053 amendments 237 and 239, RFC 0049 amendment 34: the fixes that say
// what a class hides: that an object borrows from what its constructor was
// given (WEAVEC_LIFETIMEBOUND), that a member function leaves a borrow in an
// object of its caller's (WEAVEC_ESCAPES), and a `const` too many on a local
// through which an object is changed.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.cpp
// RUN: cd %t && %weavec fix f.cpp -- -std=c++20 | FileCheck %s --check-prefix=FIX
// FIX: {{[0-9]+}} edits in 1 file (3 certain, 0 likely); no errors after
// RUN: FileCheck %s --input-file=%t/f.cpp
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %t/f.cpp -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// OUT: {{^}}open save; 2 shown, 3 counted{{$}}
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using Rows = std::vector<std::string>;

struct Command {
  virtual ~Command() = default;
  virtual void run(std::string &out) const = 0;
};

struct Show : Command {
  explicit Show(std::string_view text) : text_(text) {}
  void run(std::string &out) const override { out += text_; }
  std::string_view text_;
};

class Menu {
public:
  // CHECK: {{^}}  explicit Menu(const Rows &rows WEAVEC_LIFETIMEBOUND) : rows_(rows) {
  explicit Menu(const Rows &rows) : rows_(rows) {
    first_ = std::make_unique<Show>(rows[0]);
  }
  void second() { second_ = std::make_unique<Show>(rows_[1]); }
  std::string text() const;

private:
  const Rows &rows_;
  std::unique_ptr<Command> first_;
  std::unique_ptr<Command> second_;
};

std::string Menu::text() const {
  std::string out;
  first_->run(out);
  out += ' ';
  second_->run(out);
  return out;
}

struct Batch {
  std::vector<std::unique_ptr<Command>> commands;
};

class Filler {
public:
  explicit Filler(const Rows &rows) : rows_(rows) {}
  // CHECK: {{^}}  void fill(Batch &batch) const WEAVEC_ESCAPES;
  void fill(Batch &batch) const;

private:
  const Rows &rows_;
};

// CHECK: {{^}}void Filler::fill(Batch &batch) const WEAVEC_ESCAPES {
void Filler::fill(Batch &batch) const {
  for (const std::string &row : rows_)
    batch.commands.push_back(std::make_unique<Show>(row));
}

struct Counter {
  virtual ~Counter() = default;
  virtual int add(int by) { return total_ += by; }

private:
  int total_ = 0;
};

static int addAll(std::vector<std::unique_ptr<Counter>> &counters) {
  int all = 0;
  // CHECK: {{^}}  for (auto &counter : counters)
  for (const auto &counter : counters)
    all += counter->add(1);
  return all;
}

int main() {
  Rows rows{"open", "save"};
  Menu menu(rows);
  menu.second();
  Filler filler(rows);
  Batch batch;
  filler.fill(batch);
  std::vector<std::unique_ptr<Counter>> counters;
  for (int i = 0; i < 3; ++i)
    counters.push_back(std::make_unique<Counter>());
  std::printf("%s; %zu shown, %d counted\n", menu.text().c_str(),
              batch.commands.size(), addAll(counters));
}
