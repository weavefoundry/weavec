// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 amendment 6: a coroutine that a `std::function` made uses the
// function's own block; a copy in the frame keeps it.
#include <memory>
#include <string>
#include <vector>
#include <functional>
#include <weavec/cell.h>
#include <weavec/task.h>
using work = std::function<weavec::task<int>()>;
struct S { work g; std::string name; std::vector<std::string> all; };
void other();
weavec::task<int> put(std::string_view);
weavec::task<int> a(std::shared_ptr<weavec::cell<S>> s) { const work g = s->read()->g; co_return co_await g(); }
weavec::task<int> b(std::shared_ptr<weavec::cell<S>> s) { const std::string g = s->read()->name; co_return co_await put(g); }
weavec::task<int> c(std::shared_ptr<weavec::cell<S>> s) { const auto g = s->read()->all; co_return co_await put(g[0]); }
weavec::task<int> d(std::shared_ptr<weavec::cell<S>> s) { const auto g = s->read(); co_return co_await put(g->name); }
void e(std::shared_ptr<weavec::cell<S>> s) { const work g = s->read()->g; other(); g(); }
void f(std::shared_ptr<S> s) { const work g = s->g; other(); g(); }
weavec::task<int> h(std::shared_ptr<S> s) { const work g = s->g; co_return co_await g(); }
weavec::task<int> i(std::shared_ptr<S> s) { co_return co_await s->g(); } // expected-error {{what is awaited uses 's->g', a borrow into 's', which may change before it is done [weavec-safe:stale-borrow]}}
void j(std::shared_ptr<S> s) { const work g = s->g; s->g = nullptr; g(); } // expected-error {{'s->g' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
void k(S &s) { const work g = s.g; s.g = nullptr; g(); }
void l(std::vector<work> &s) { const work g = s[0]; s.clear(); g(); }
struct T { std::vector<work> all; void m() { const work g = all[0]; all.clear(); g(); } };
weavec::task<int> n(std::vector<work> &s) { const work g = s[0]; co_await g(); s.clear(); co_return co_await g(); }
void o() { std::string t; std::vector<work> s; s.push_back([&]() -> weavec::task<int> { return put(t); }); const work g = s[0]; s.clear(); g(); }
