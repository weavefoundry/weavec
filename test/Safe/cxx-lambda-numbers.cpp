// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 168: a result of a callable that names objects is no borrow of
// a number that the callable captured; and a struct of numbers, given by value, is
// kept by nobody.
#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <tuple>
#include <vector>
namespace n_aq {
struct P { float x; };
struct E { unsigned i; };
struct Term {
  std::span<P> values;
  P &one(std::size_t row) const { return values[row]; }
  P &two(E, std::size_t row) const { return values[row]; }
};
struct Term2 {
  std::span<P> values;
  P &two(E, std::size_t row) const;
  P &one(std::size_t row) const;
};
struct Chunk {
  Term term;
  Term2 term2;
  P &a(std::size_t row) const { return [&] () -> P & { return term.one(row); }(); }
  P &b(std::size_t row) const { return [&] () -> P & { return term.two(E{}, row); }(); }
  P &c(std::size_t row) const { return [&] () -> P & { return term2.one(row); }(); }
  P &d(std::size_t row) const { return [&] () -> P & { return term2.two(E{}, row); }(); }
  P &e(std::size_t row) const { return [&] () -> P & { E e{}; return term.two(e, row); }(); }
  P &f(std::size_t row) const { return [&] () -> P & { return term.values[row]; }(); }
};
struct V { std::span<int> v; };
int &n1(std::size_t row, V v) { return [&]() -> int & { return v.v[row]; }(); }
unsigned &n2(unsigned row) { return [&]() -> unsigned & { return row; }(); } // expected-error {{a reference to 'row' is returned, and it does not outlive the function [weavec-safe:escape]}}
const char *n3(unsigned row) { return [&] { return (const char *)&row; }(); } // expected-error {{what is returned points into 'row', which does not outlive the function [weavec-safe:escape]}}
struct W { int &r; };
W n4(int row) { return [&] { return W{row}; }(); } // expected-error {{what is returned points into 'row', which does not outlive the function [weavec-safe:escape]}}
struct Q { int x; };
Q &n5(int row) { Q q{row}; return [&]() -> Q & { return q; }(); } // expected-error {{a reference to 'q' is returned, and it does not outlive the function [weavec-safe:escape]}}
std::tuple<int &> n6(int row) { return [&] { return std::tuple<int &>(row); }(); } // expected-error {{what is returned points into 'row', which does not outlive the function [weavec-safe:escape]}}
std::function<int()> n7(int row) { return [&] { return std::function<int()>([&] { return row; }); }(); } // expected-error {{the callable that is returned captures 'row' by reference, and its type does not show it [weavec-safe:escape]}}
auto n8(int row) { return [&] { return [&] { return row; }; }(); } // expected-error {{what is returned points into 'row', which does not outlive the function [weavec-safe:escape]}}
struct VV { std::span<int> v; int own; };
int &n9(std::size_t row, VV v) { return [&]() -> int & { return row ? v.own : v.v[row]; }(); } // expected-error {{what is returned points into 'v', which does not outlive the function [weavec-safe:escape]}}
std::span<int> n10(std::size_t row, V v) { return [&] { return v.v.subspan(row); }(); }
std::span<int> n11(std::size_t row) { int a[4]{}; V v{a}; return [&] { return v.v.subspan(row); }(); } // expected-error {{what is returned points into 'a', which does not outlive the function [weavec-safe:escape]}}
int &n12(std::size_t row) { int a[4]{}; V v{a}; return [&]() -> int & { return v.v[row]; }(); } // expected-error {{a reference to 'a' is returned, and it does not outlive the function [weavec-safe:escape]}}
V &n13(V v) { return [&]() -> V & { return v; }(); } // expected-error {{a reference to 'v' is returned, and it does not outlive the function [weavec-safe:escape]}}
}
namespace n_lk {
struct Entity { unsigned index = 0; };
struct Event { Entity entity; };
class Commands {
public:
  void despawn(Entity entity);

private:
  struct Command {
    virtual ~Command() = default;
    virtual void apply() = 0;
  };
  std::vector<std::unique_ptr<Command>> queue_;
};
struct Reader {
  const std::vector<Event> &events;
  template <class F> void each(F &&f) const {
    for (const Event &event : events)
      f(event);
  }
};
void accepted(const Reader &reader, Commands &commands) {
  for (const Event &event : reader.events)
    commands.despawn(event.entity);
}
void rejected(const Reader &reader, Commands &commands) {
  reader.each([&](const Event &event) {
    const Entity copy = event.entity;
    commands.despawn(copy);
  });
}
}
