// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046, amendment 67: a visitor that takes what it is given as const, or
// copies it, only reads the variant.
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <weavec.h>
namespace w150 {
struct Block; using Blocks = std::vector<std::unique_ptr<Block>>;
struct Leaf { std::string text; }; struct Quote { Blocks blocks; };
struct Block { std::variant<Leaf, Quote> node; };
template <class... F> struct overload : F... { using F::operator()...; };
std::size_t a1(const Blocks &b) { std::size_t n = 0; for (const auto &x : b) std::visit([&](const auto &v) { n += sizeof v; }, x->node); return n; }
std::size_t a2(const Blocks &b) { std::size_t n = 0; for (const auto &x : b) std::visit([&](auto &v) { n += sizeof v; }, x->node); return n; } // expected-error {{'x' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
std::size_t a3(const Blocks &b) { std::size_t n = 0; for (const auto &x : b) std::visit(overload{[&](const Leaf &l) { n += l.text.size(); }, [&](const Quote &q) { n += a3(q.blocks); }}, x->node); return n; }
std::size_t a4(const Blocks &b) { std::size_t n = 0; for (const auto &x : b) std::visit(overload{[&](Leaf &l) { n += l.text.size(); }, [&](const Quote &q) { n += a4(q.blocks); }}, x->node); return n; } // expected-error {{'x' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
std::size_t a5(const Blocks &b) { std::size_t n = 0; for (const auto &x : b) if (const auto *l = std::get_if<Leaf>(&x->node)) n += l->text.size(); return n; }
std::size_t a6(const Blocks &b) { std::size_t n = 0; for (const auto &x : b) if (auto *l = std::get_if<Leaf>(&x->node)) n += l->text.size(); return n; }
struct Count { std::size_t n = 0; void operator()(const Leaf &l) { n += l.text.size(); } void operator()(const Quote &q) { for (const auto &x : q.blocks) std::visit(*this, x->node); } };
std::size_t a7(const Blocks &b) { Count c; for (const auto &x : b) std::visit(c, x->node); return c.n; }
std::size_t a8(const Blocks &b) { std::size_t n = 0; for (const auto &x : b) std::visit([&](auto &&v) { n += sizeof v; }, x->node); return n; } // expected-error {{'x' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
std::size_t b1(const std::unique_ptr<int> &p) { return std::hash<int>{}(*p); }
int b2(const std::unique_ptr<std::string> &p) { return std::holds_alternative<Leaf>(std::variant<Leaf, int>(1)) ? 1 : (int)p->size(); }
bool b3(const std::unique_ptr<Block> &p) { return std::holds_alternative<Leaf>(p->node); }
const std::string &b4(const std::unique_ptr<Block> &p) { return std::get<Leaf>(p->node).text; }
struct Shared { std::variant<int *, std::unique_ptr<int>> v; };
void c1(const std::unique_ptr<Shared> &s) { std::visit([](const auto &p) { if (p) *p = 1; }, s->v); } // expected-error {{'p' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
void c2(const std::unique_ptr<Shared> &s) { std::visit([](auto &p) { if (p) *p = 1; }, s->v); } // expected-error {{'s' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
int c3(const std::unique_ptr<Shared> &s) { return std::visit([](const auto &p) { return p ? *p : 0; }, s->v); }
int c4(const std::unique_ptr<Block> &a, const std::unique_ptr<Block> &b) { return std::visit([](const auto &x, const auto &y) { return int(sizeof x + sizeof y); }, a->node, b->node); }
int c5(const std::unique_ptr<Block> &a, const std::unique_ptr<Block> &b) { return std::visit([](const auto &x, auto &y) { return int(sizeof x + sizeof y); }, a->node, b->node); } // expected-error {{'a' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
} // namespace w150
