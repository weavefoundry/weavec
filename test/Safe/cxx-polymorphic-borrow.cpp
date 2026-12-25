// RFC 0053 §6 (D5): a reference or a pointer to a polymorphic
// object points into the object that owns it, as one to any class does: only a
// value a member function returns is taken to borrow nothing.
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

struct Shape {
  virtual ~Shape() = default;
  virtual const std::string &label() const { return name; }
  std::string name = "shape";
};
struct Base {
  virtual ~Base() = default;
  virtual const std::string &label() const = 0;
};
struct Named : Base {
  std::string text = "named";
  const std::string &label() const override { return text; }
};

namespace smart_pointers {
std::size_t dereferenced(std::unique_ptr<Shape> s) {
  const Shape &b = *s;
  s.reset();
  return b.name.size(); // expected-error {{'b' points into 's', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t got(std::shared_ptr<Shape> s) {
  const Shape *b = s.get();
  s = nullptr;
  return b->name.size(); // expected-error {{'b' points into 's', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t virtualResult(std::unique_ptr<Base> s) {
  const std::string &b = s->label();
  s.reset();
  return b.size(); // expected-error {{'b' points into 's', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t downcast(std::unique_ptr<Base> s) {
  const auto *b = dynamic_cast<const Named *>(s.get());
  s.reset();
  return b == nullptr ? 0 : b->text.size(); // expected-error {{'b' points into 's', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t moved(std::unique_ptr<Shape> s) {
  const Shape &b = *s;
  std::unique_ptr<Shape> t = std::move(s);
  const std::size_t size = b.name.size();
  t.reset();
  return size + b.name.size(); // expected-error {{'b' points into 't', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
// The object is replaced after its last use.
std::size_t used(std::unique_ptr<Shape> s) {
  const Shape &b = *s;
  const std::size_t size = b.name.size();
  s.reset();
  return size;
}
} // namespace smart_pointers

namespace containers {
std::size_t element(std::vector<std::unique_ptr<Shape>> v) {
  const Shape &b = *v[0];
  v.clear();
  return b.name.size(); // expected-error {{'b' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t handle(std::vector<std::unique_ptr<Shape>> v) {
  const std::unique_ptr<Shape> &b = v.front();
  v.clear();
  return b->name.size(); // expected-error {{'b' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t mapped(std::map<int, std::unique_ptr<Shape>> v) {
  const Shape &b = *v.at(1);
  v.clear();
  return b.name.size(); // expected-error {{'b' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t optional(std::optional<Shape> v) {
  const Shape &b = *v;
  v.reset();
  return b.name.size(); // expected-error {{'b' points into 'v', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t loop(const std::vector<std::unique_ptr<Shape>> &v) {
  std::size_t n = 0;
  for (const auto &s : v)
    n += s->label().size();
  return n;
}
} // namespace containers

namespace members {
struct Holder {
  std::unique_ptr<Shape> shape = std::make_unique<Shape>();
  Shape &get() { return *shape; }
  const Shape *peek() const { return shape.get(); }
  void drop() { shape.reset(); }
  std::size_t own() {
    const Shape &b = *shape;
    drop();
    return b.name.size(); // expected-error {{'b' points into 'shape', which 'drop' may have changed [weavec-safe:stale-borrow]}}
  }
};
std::size_t reference(Holder h) {
  const Shape &b = h.get();
  h.drop();
  return b.name.size(); // expected-error {{'b' points into 'h.shape', which 'drop' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t pointer(Holder h) {
  const Shape *b = h.peek();
  h.drop();
  return b->name.size(); // expected-error {{'b' points into 'h.shape', which 'drop' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t twice(Holder h) {
  const std::size_t first = h.get().name.size();
  h.drop();
  return first;
}
} // namespace members

namespace functions {
const std::string &label(const Base &b) { return b.label(); }
std::size_t argument(std::unique_ptr<Base> s) {
  const std::string &b = label(*s);
  s.reset();
  return b.size(); // expected-error {{'b' points into 's', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
const Shape &local() {
  const auto s = std::make_unique<Shape>();
  return *s; // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
} // namespace functions

// What a function changes through the object it is lent leaves the object's
// own borrow as good as a call on the object does.
struct Engine {
  virtual ~Engine() = default;
  virtual int run(int) = 0;
};
std::unique_ptr<Engine> makeEngine(std::string &log WEAVEC_LIFETIMEBOUND);
int valueOf(Engine &engine, int x) { return engine.run(x); }
int lentAgain() {
  std::string log;
  auto engine = makeEngine(log);
  const int first = valueOf(*engine, 1);
  return first + valueOf(*engine, 2) + engine->run(3);
}
std::size_t lentOver() {
  std::string log;
  auto engine = makeEngine(log);
  const std::string_view text = log;
  valueOf(*engine, 1);
  return text.size(); // expected-error {{'text' points into 'log', which the call to 'valueOf' may reach through '*engine' [weavec-safe:stale-borrow]}}
}
