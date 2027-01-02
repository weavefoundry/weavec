// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0052 amendment 29: a map's insert_or_assign keeps what it is given, so
// that a borrow of what a moved pointer owns is one of the map's.
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <weavec.h>

struct File {
  std::string text;
};
struct Node {
  virtual ~Node() = default;
};
struct Leaf : Node {
  std::string text;
};

class Files {
  std::map<std::string, std::unique_ptr<File>> files_;
  std::unordered_map<int, std::unique_ptr<File>> byNumber_;
  std::map<std::string, std::unique_ptr<Node>> nodes_;

public:
  File &add(std::string name) {
    auto file = std::make_unique<File>();
    File &made = *file;
    files_.insert_or_assign(std::move(name), std::move(file));
    made.text = "new";
    return made;
  }
  Leaf &leaf(const std::string &name) {
    auto leaf = std::make_unique<Leaf>();
    Leaf &made = *leaf;
    nodes_.insert_or_assign(name, std::move(leaf));
    return made;
  }
  File *numbered(int number) {
    auto file = std::make_unique<File>();
    File *made = file.get();
    byNumber_.insert_or_assign(number, std::move(file));
    return made;
  }
  File &assigned(const std::string &name) {
    auto file = std::make_unique<File>();
    File &made = *file;
    files_[name] = std::move(file);
    return made;
  }
  // What stood at the key is destroyed.
  void replaced(const std::string &name) {
    auto &first = add(name);
    files_.insert_or_assign(name, std::make_unique<File>());
    first.text = "gone"; // expected-error {{'first' points into 'files_', which 'insert_or_assign' may have changed [weavec-safe:stale-borrow]}}
  }
  void twice() {
    auto one = std::make_unique<File>();
    File &made = *one;
    files_.insert_or_assign("a", std::move(one));
    files_.insert_or_assign("a", std::make_unique<File>());
    made.text = "gone"; // expected-error {{'made' points into 'files_', which 'insert_or_assign' may have changed [weavec-safe:stale-borrow]}}
  }
  void cleared() {
    auto one = std::make_unique<File>();
    File &made = *one;
    files_.insert_or_assign("a", std::move(one));
    files_.clear();
    made.text = "gone"; // expected-error {{'made' points into 'files_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  }
  // A map's emplace destroys what it was given if the key is there.
  File &emplaced(const std::string &name) {
    auto file = std::make_unique<File>();
    File &made = *file;
    files_.emplace(name, std::move(file));
    return made; // expected-error {{'made' points into 'file', which was moved [weavec-safe:stale-borrow]}} // expected-error {{what is returned points into 'file', which does not outlive the function [weavec-safe:escape]}}
  }
};

File &local() {
  std::map<int, std::unique_ptr<File>> files;
  auto file = std::make_unique<File>();
  File &made = *file;
  files.insert_or_assign(1, std::move(file));
  return made; // expected-error {{what is returned points into 'files', which does not outlive the function [weavec-safe:escape]}}
}

// The key is moved too, and its characters are not followed.
const char *key(std::map<std::string, int> &map) {
  std::string name = "a long name that is on the heap";
  const char *text = name.c_str();
  map.insert_or_assign(std::move(name), 1);
  return text; // expected-error {{'text' points into 'name', which was moved [weavec-safe:stale-borrow]}} // expected-error {{what is returned points into 'name', which does not outlive the function [weavec-safe:escape]}}
}
std::string_view value(std::map<int, std::string> &map WEAVEC_LIFETIMEBOUND) {
  std::string name = "a long name that is on the heap";
  std::string_view text = name;
  map.insert_or_assign(1, std::move(name));
  return text; // expected-error {{'text' points into 'name', which was moved [weavec-safe:stale-borrow]}} // expected-error {{what is returned points into 'name', which does not outlive the function [weavec-safe:escape]}}
}
