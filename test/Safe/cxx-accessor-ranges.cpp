// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 150: a pair of accessors that make a range. The one that
// is not 'const' gives access, as 'begin' does.
#include <memory>
#include <ranges>
#include <vector>
struct Block { int size = 0; };
class Function {
public:
  auto blocks() {
    return blocks_ | std::views::transform([](std::unique_ptr<Block> &b) -> Block & { return *b; });
  }
  auto blocks() const {
    return blocks_ | std::views::transform(
                         [](const std::unique_ptr<Block> &b) -> const Block & { return *b; });
  }
private:
  std::vector<std::unique_ptr<Block>> blocks_;
};
int sum(Function &f) {
  int n = 0;
  for (Block &b : f.blocks())
    n += b.size;
  return n;
}
class Changed {
public:
  auto blocks() {
    blocks_.clear(); // expected-error {{'this->blocks_' is changed in a member function that is 'const' or has a 'const' overload, which only gives access [weavec-safe:owner-path]}}
    return blocks_ | std::views::transform(
                         [](std::unique_ptr<Block> &b) -> Block & { return *b; });
  }
  auto blocks() const {
    return blocks_ | std::views::transform(
                         [](const std::unique_ptr<Block> &b) -> const Block & { return *b; });
  }

private:
  std::vector<std::unique_ptr<Block>> blocks_;
};
struct Functions {
  Function next();
};
int stale(Function &f, Functions &g) {
  int n = 0;
  for (Block &b : f.blocks()) { // expected-error {{the loop over 'f.blocks()' continues after 'operator=' may have changed 'f' [weavec-safe:stale-borrow]}}
    f = g.next();
    n += b.size; // expected-error {{'b' points into 'f', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  }
  return n;
}
