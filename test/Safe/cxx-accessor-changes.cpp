// RFC 0068 amendment 4: what an object of an aliased class owns is changed
// through an element of it, or an accessor, as through its member.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <weavec.h>

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>
struct Lines {
  std::vector<std::string> text;
  void add(const std::string &s) { text.push_back(s); }
};
struct WEAVEC_ALIASED Node {
  Lines lines;
  std::vector<Lines> more;
  std::shared_ptr<Lines> shared;
  Lines &get() { return lines; }
  Lines &second() { return more[1]; }
  Lines &elsewhere() { return *shared; }
};
using Shared = std::shared_ptr<Node>;
void member(Shared &node, const std::string &s) {
  node->lines.add(s);
}
void accessor(Shared &node, const std::string &s) {
  node->get().add(s);
}
void element(Shared &node, const std::string &s) {
  node->more[0].add(s);
}
void element_of_accessor(Shared &node, const std::string &s) {
  node->second().add(s);
}
void in_another(Shared &node, const std::string &s) {
  node->elsewhere().add(s); // expected-error {{'node->elsewhere()' is reached through a 'std::shared_ptr', and 'add' may change what it owns [weavec-safe:owner-path]}}
}
void other_shared(Shared &node, const std::string &s) {
  node->shared->add(s); // expected-error {{'node->shared' is reached through a 'std::shared_ptr', and 'add' may change what it owns [weavec-safe:owner-path]}}
}
// (Another name for it.)
std::size_t still_ends(Shared &node, Shared &other) {
  const std::string &first = node->more[0].text[0];
  other->more[0].add("x");
  return first.size();
}
std::size_t ends_by_accessor(Shared &node, Shared &other) {
  const std::string &first = node->get().text[0];
  other->get().add("x");
  return first.size(); // expected-error {{'first' points into what an object of a WEAVEC_ALIASED class owns, which 'add' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}

struct Share {
  std::shared_ptr<int> p;
};
struct Slots {
  std::array<Share, 8> items;
  std::vector<Lines> all;
  void open_first() {
    for (std::size_t i = 7; i > 0; --i)
      items[i] = std::move(items[i - 1]);
  }
};
