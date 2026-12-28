// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// Correct code that gives a container or an algorithm a range: the allocator
// that a constructor's default argument makes is kept nowhere, and
// the value that `std::fill` is given by a reference is not one of the places
// that it assigns (RFC 0053, amendment 175).
#include <algorithm>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

struct Part {
  long x = 1;
  const char *y = "a";
};
struct Whole {
  Part parts[2];
};
struct Node {
  long v = 0;
  Node *next = nullptr;
  std::vector<Node *> kids;
};
struct Tree {
  std::vector<std::unique_ptr<Node>> all;
  Node *root = nullptr;
};

// The allocator that the constructor makes itself is no borrow that it keeps
// in what the pointers are to.
long copies() {
  Whole whole;
  std::vector<Part> copy(std::begin(whole.parts), std::end(whole.parts));
  std::vector<Part> again(copy.begin(), copy.end());
  return static_cast<long>(copy.size() + again.size()) + whole.parts[0].x +
         copy[0].x;
}

// What the elements of a range are given is read, not assigned.
long filled(Tree &tree) {
  std::vector<Node *> slots(3);
  std::fill(slots.begin(), slots.end(), tree.root);
  std::fill_n(slots.begin(), 2, tree.root);
  std::replace(slots.begin(), slots.end(), static_cast<Node *>(nullptr),
               tree.root);
  std::ranges::fill(slots, tree.root);
  return static_cast<long>(slots.size());
}

// The elements that are assigned still hold what they are given.
void kept(std::vector<std::string_view> &names) {
  std::string name = "abc";
  std::string_view view = name;
  std::fill(names.begin(), names.end(), view); // expected-error {{a borrow of 'name' is stored in 'names.begin()', which outlives it [weavec-safe:escape]}}
}
long stale() {
  std::string name = "abc";
  std::vector<std::string_view> names(3);
  std::string_view view = name;
  std::fill(names.begin(), names.end(), view);
  name += "d";
  return static_cast<long>(names[0].size()); // expected-error {{'names' points into 'name', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
}
