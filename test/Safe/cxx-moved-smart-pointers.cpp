// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0044, amendment 28: a smart pointer that was moved is null, by the
// standard: a function may leave a member or what a reference names so, and
// others may see it. (Not a string, whose value is not said; and the function
// that moved it still does not use it.)
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
namespace w123 {
struct Shape { std::string name; };
void sink(std::unique_ptr<Shape> s);
void seen(std::shared_ptr<Shape> s);
struct Slot {
  std::unique_ptr<Shape> shape;
  std::shared_ptr<Shape> shared;
  std::weak_ptr<Shape> weak;
  std::string text;
  std::optional<std::string> maybe;
  std::unique_ptr<Shape> all[2];
  void give() { sink(std::move(shape)); }
  void give2() { seen(std::move(shared)); }
  std::unique_ptr<Shape> take() { return std::move(shape); }
  std::weak_ptr<Shape> take2() { return std::move(weak); }
  std::string take3() { return std::move(text); } // expected-error {{'text' is left moved when the function returns [weavec-safe:owner-moved]}}
  std::optional<std::string> take4() { return std::move(maybe); } // expected-error {{'maybe' is left moved when the function returns [weavec-safe:owner-moved]}}
  void helper();
  void twice() { sink(std::move(shape)); helper(); }
  void twice3() { std::string t = std::move(text); helper(); text = t; }
  void uses() { sink(std::move(shape)); shape->name += "x"; } // expected-error {{'shape' is used after it was moved [weavec-safe:owner-moved]}}
  void uses2() { sink(std::move(shape)); sink(std::move(shape)); } // expected-error {{'shape' is used after it was moved [weavec-safe:owner-moved]}}
  void sets() { sink(std::move(shape)); shape = std::make_unique<Shape>(); shape->name += "x"; }
  void element() { sink(std::move(all[0])); }
  void lambda() { auto f = [this] { sink(std::move(shape)); }; f(); }
};
void out(std::unique_ptr<Shape> &p) { sink(std::move(p)); }
void out2(std::string &p, std::vector<std::string> &v) { v.push_back(std::move(p)); } // expected-error {{'p' is left moved when the function returns [weavec-safe:owner-moved]}}
void member(Slot &s) { sink(std::move(s.shape)); }
void local() { auto p = std::make_unique<Shape>(); sink(std::move(p)); out(p); } // expected-error {{'p' is used after it was moved [weavec-safe:owner-moved]}}
void local2() { Slot s; sink(std::move(s.shape)); s.helper(); }
void local3() { Slot s; std::string t = std::move(s.text); s.helper(); }
void borrowed(Slot &s) { Shape &q = *s.shape; sink(std::move(s.shape)); q.name += "x"; } // expected-error {{'q' points into 's.shape', which was moved [weavec-safe:stale-borrow]}}
} // namespace w123
