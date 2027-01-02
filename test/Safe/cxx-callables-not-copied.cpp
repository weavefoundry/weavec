// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 216: a function that keeps texts of an object which holds
// callables too copies no callable, by the type of what it stores them in.
#include <any>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <weavec.h>
namespace w106 {
struct Box {
  std::string id;
  std::variant<int, std::string> content;
  std::vector<std::unique_ptr<Box>> children;
  std::function<void(const Box &)> onClick;
};
struct Fill { int area; std::string_view color; };
struct Text { int x; std::string_view text; };
using Command = std::variant<Fill, Text>;
static void one(const Box &WEAVEC_ESCAPES box, std::vector<Command> &out) {
  out.push_back(Fill{1, box.id});
}
static void two(const Box &WEAVEC_ESCAPES box, std::vector<Command> &out) {
  if (const auto *text = std::get_if<std::string>(&box.content))
    out.push_back(Text{1, *text});
}
static void three(const Box &WEAVEC_ESCAPES box, std::vector<Command> &out) {
  out.push_back(Fill{1, "x"});
  for (const auto &child : box.children)
    three(*child, out);
}
static void four(const Box &WEAVEC_ESCAPES box, std::vector<Fill> &out) {
  out.push_back(Fill{1, box.id});
}
static void five(const Box &box, std::vector<Box> &out) { // keeps
  Box b;
  b.onClick = box.onClick;
  out.push_back(std::move(b));
}
int t1() {
  Box root;
  int n = 0;
  root.onClick = [&n](const Box &) { ++n; };
  std::vector<Command> c;
  one(root, c);
  return n;
}
int t2() {
  Box root;
  int n = 0;
  root.onClick = [&n](const Box &) { ++n; };
  std::vector<Command> c;
  two(root, c);
  return n;
}
int t3() {
  Box root;
  int n = 0;
  root.onClick = [&n](const Box &) { ++n; };
  std::vector<Command> c;
  three(root, c);
  return n;
}
int t4() {
  Box root;
  int n = 0;
  root.onClick = [&n](const Box &) { ++n; };
  std::vector<Fill> c;
  four(root, c);
  return n;
}
int t5() {
  std::vector<Box> c;
  Box root;
  int n = 0;
  root.onClick = [&n](const Box &) { ++n; };
  five(root, c); // expected-error {{'root' holds a callable that uses 'n', and 'five' may keep a copy of it [weavec-safe:escape]}}
  return n;
}
} // namespace w106
namespace w109 {
// Amendment 216: what a struct of numbers and texts is made from the callables in an object are not in.
struct Box {
  std::string id;
  std::vector<std::unique_ptr<Box>> children;
  std::function<void(const Box &)> onClick;
};
struct Row { std::string_view id; const Box *box; };
struct Hook { std::string_view id; std::function<void(const Box &)> run; };
struct Any { std::string_view id; std::any value; };
struct Shape { virtual ~Shape() = default; };
struct Fancy : Shape { explicit Fancy(std::function<void(const Box &)> f) : f(std::move(f)) {} std::function<void(const Box &)> f; };
struct Holder { std::string_view id; std::unique_ptr<Shape> shape; };
static void rows(const Box &WEAVEC_ESCAPES box, std::vector<Row> &out) { out.push_back({box.id, &box}); }
static void hooks(const Box &WEAVEC_ESCAPES box, std::vector<Hook> &out) { out.push_back(Hook{box.id, box.onClick}); }
static void anys(const Box &WEAVEC_ESCAPES box, std::vector<Any> &out) { out.push_back(Any{box.id, box.onClick}); }
static void shapes(const Box &WEAVEC_ESCAPES box, std::vector<Holder> &out) { out.push_back(Holder{box.id, std::make_unique<Fancy>(box.onClick)}); }
static void copies(const Box &box, std::vector<std::function<void(const Box &)>> &out) { out.push_back(box.onClick); }
#define ROOT(C) std::vector<C> c; Box root; int n = 0; root.onClick = [&n](const Box &) { ++n; };
int b2() { ROOT(Hook) hooks(root, c); return n; } // expected-error {{'root' holds a callable that uses 'n', and 'hooks' may keep a copy of it [weavec-safe:escape]}}
int b3() { ROOT(Any) anys(root, c); return n; } // expected-error {{'root' holds a callable that uses 'n', and 'anys' may keep a copy of it [weavec-safe:escape]}}
int b4() { ROOT(Holder) shapes(root, c); return n; } // expected-error {{'root' holds a callable that uses 'n', and 'shapes' may keep a copy of it [weavec-safe:escape]}} // expected-error {{'root' is destroyed before 'c', whose destructor may use it [weavec-safe:stale-borrow]}}
int b5() { ROOT(std::function<void(const Box &)>) copies(root, c); return n; } // expected-error {{'root' holds a callable that uses 'n', and 'copies' may keep a copy of it [weavec-safe:escape]}}
} // namespace w109
