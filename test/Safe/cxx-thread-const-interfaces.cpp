// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046, amendment 69: an interface whose functions are all 'const' is safe to
// share; a downcast to what may be changed, through 'const', is an error.
#include <memory>
#include <thread>
#include <utility>
#include <vector>
#include <weavec.h>
struct Shape { virtual ~Shape() = default; virtual int hit(int) const = 0; };
struct Ball final : Shape { int r = 1; int hit(int i) const override { return i + r; } void grow() { r++; } };
struct Scene { std::vector<std::unique_ptr<Shape>> shapes; int hit(int i) const { return shapes[0]->hit(i); }
  void sneak() const { dynamic_cast<Ball *>(shapes[0].get())->r = 1; } // expected-error {{'this->shapes[0]' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  void sneak2() const { static_cast<Ball &>(*shapes[0]).grow(); } // expected-error {{'this->shapes[0]' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
};
void ok1(const Scene &s) { std::jthread a([&s] { s.hit(1); }); s.hit(2); }
void bad1(const Scene &s) { std::jthread a([&s] { dynamic_cast<Ball *>(s.shapes[0].get())->r = 1; }); s.hit(2); } // expected-error {{'s.shapes[0]' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
void bad2(const Scene &s) { std::jthread a([&s] { static_cast<Ball &>(*s.shapes[0]).grow(); }); s.hit(2); } // expected-error {{'s.shapes[0]' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
void bad3(const Scene &s) { std::jthread a([&s] { s.hit(2); }); static_cast<Ball &>(*s.shapes[0]).grow(); } // expected-error {{'s.shapes[0]' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
struct Act { virtual ~Act() = default; virtual void go() = 0; };
struct Count final : Act { int n = 0; void go() override { n++; } };
struct Acts { std::vector<std::unique_ptr<Act>> all; void go() const { all[0]->go(); } };
void bad4(const Acts &s) { std::jthread a([&s] { s.go(); }); s.go(); } // expected-error {{'s' is used while the thread 'a' may be changing it [weavec-safe:thread-lent]}}
struct Base { virtual ~Base() = default; virtual void go() = 0; };
struct Mid : Base { virtual int get() const = 0; };
struct Num final : Mid { int n = 0; void go() override { n++; } int get() const override { return n; } };
struct Mids { std::vector<std::unique_ptr<Mid>> all; void go() const { all[0]->go(); } int get() const { return all[0]->get(); } };
void bad5(const Mids &s) { std::jthread a([&s] { s.go(); }); s.get(); } // expected-error {{'s' is used while the thread 'a' may be changing it [weavec-safe:thread-lent]}}
struct Lazy { virtual ~Lazy() = default; virtual int get() const = 0; };
struct Memo final : Lazy { mutable int n = 0; int get() const override { return ++n; } };
void bad6(const std::vector<std::unique_ptr<Lazy>> &s) { std::jthread a([&s] { s[0]->get(); }); s[0]->get(); } // expected-error {{'s' is used while the thread 'a' may be changing it [weavec-safe:thread-lent]}}
