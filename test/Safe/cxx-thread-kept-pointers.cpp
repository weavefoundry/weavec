// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046, amendment 68: two parameters that a thread and the function use, of
// which one leads to the other by a pointer or a shared pointer.
#include <memory>
#include <thread>
#include <utility>
#include <vector>
#include <weavec.h>
struct Shape { virtual ~Shape() = default; virtual int hit(int) const = 0; };
struct Ball final : Shape { int r = 1; int hit(int i) const override { return i + r; } };
struct Tex { std::vector<int> bits; };
struct Skin final : Shape { std::shared_ptr<const Tex> t; int hit(int i) const override { return t->bits[i]; } };
class Scene { public: int trace(int i) const { return shapes_.empty() ? 0 : shapes_[0]->hit(i); } std::vector<std::unique_ptr<Shape>> shapes_; int k = 0; };
void ok1(const Scene &scene, std::vector<int> &row) { std::jthread one([&scene, &row] { row[0] = scene.trace(1); }); int k = scene.trace(2); (void)k; }
struct Image { std::vector<int> px; int w = 0; };
void ok2(const Scene &scene, Image &image) { std::jthread one([&scene, &image] { image.w = scene.trace(1); }); std::jthread two([&scene] { scene.trace(1); }); }
void bad1(const Scene &scene, int &n) { std::jthread one([&n] { n = 1; }); int k = scene.trace(2); (void)k; } // expected-error {{'scene' is read while the thread 'one' may be changing 'n', which may be the same object [weavec-safe:thread-lent]}}
struct Pose { int x = 0; };
void bad2(const Scene &scene, Pose &p) { std::jthread one([&p] { p.x = 1; }); int k = scene.trace(2); (void)k; } // expected-error {{'scene' is read while the thread 'one' may be changing 'p', which may be the same object [weavec-safe:thread-lent]}}
struct Node { virtual ~Node() = default; virtual int get() const = 0; };
struct Leaf final : Node { const int *p = nullptr; int get() const override { return *p; } };
struct Tree { std::vector<std::unique_ptr<Node>> nodes; int get() const { return nodes[0]->get(); } };
void bad3(const Tree &t, std::vector<int> &row) { std::jthread one([&row] { row[0] = 1; }); int k = t.get(); (void)k; } // expected-error {{'t' is changed while the thread 'one' may be changing 'row', which may be the same object [weavec-safe:thread-lent]}}
struct Cell { virtual ~Cell() = default; virtual int get() const = 0; };
struct Shared final : Cell { std::shared_ptr<std::vector<int>> p; int get() const override { return (*p)[0]; } };
struct Cells { std::vector<std::unique_ptr<Cell>> cells; int get() const { return cells[0]->get(); } };
void bad4(const Cells &t, std::vector<int> &row) { std::jthread one([&row] { row[0] = 1; }); int k = t.get(); (void)k; } // expected-error {{'t' is changed while the thread 'one' may be changing 'row', which may be the same object [weavec-safe:thread-lent]}}
struct Ptr { const int *p; int get() const { return *p; } };
void bad5(const Ptr &t, std::vector<int> &row) { std::jthread one([&row] { row[0] = 1; }); int k = t.get(); (void)k; } // expected-error {{'t' is changed while the thread 'one' may be changing 'row', which may be the same object [weavec-safe:thread-lent]}}
void bad6(const std::vector<Ptr> &t, std::vector<int> &row) { std::jthread one([&row] { row[0] = 1; }); int k = t[0].get(); (void)k; } // expected-error {{'t' is changed while the thread 'one' may be changing 'row', which may be the same object [weavec-safe:thread-lent]}}
void ok3(const std::vector<int> &a, std::vector<int> &row) { std::jthread one([&row] { row[0] = 1; }); int k = a[0]; (void)k; }
void bad7(const std::vector<std::vector<int>> &a, int &n) { std::jthread one([&n] { n = 1; }); int k = a[0][0]; (void)k; } // expected-error {{'a' is read while the thread 'one' may be changing 'n', which may be the same object [weavec-safe:thread-lent]}}
