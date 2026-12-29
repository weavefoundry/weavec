// RUN: %weavec_cxx %cxx_threads -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046 amendment 58: threads that start in an assignment, in what the
// library makes, and with a pointer to a local that refers to another.
#include <array>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>
struct Shared { std::mutex mutex; int n = 0; };
int p0() { int n = 0; std::thread t; { auto work = [&n] { ++n; }; t = std::thread(work); } int v = n; t.join(); return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int p1() { int n = 0; std::thread t; t = std::thread([&n] { ++n; }); int v = n; t.join(); return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int p2() { Shared s; std::thread t; t = std::thread([&s] { std::lock_guard l(s.mutex); ++s.n; }); int v = s.n; t.join(); return v; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int p3() { Shared s; std::thread t; auto work = [&s] { std::lock_guard l(s.mutex); ++s.n; }; t = std::thread(work); int v = s.n; t.join(); return v; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int p4() { Shared s; auto work = [&s] { std::lock_guard l(s.mutex); ++s.n; }; std::thread t(work); int v = s.n; t.join(); return v; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int p5() { Shared s; std::thread t; { auto work = [&s] { std::lock_guard l(s.mutex); ++s.n; }; t = std::thread(work); } t.join(); return s.n; }
int q0() { int n = 0; std::jthread t; t = std::jthread([&n] { ++n; }); t = std::jthread(); return n; }
int q1() { int n = 0; std::jthread t; t = std::jthread([&n] { ++n; }); t = std::jthread([&n] { ++n; }); int v = n; t.join(); return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}} // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int q2() { int n = 0; std::future<void> t; t = std::async(std::launch::async, [&n] { ++n; }); int v = n; t.get(); return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int q3() { int n = 0; std::future<void> t; t = std::async(std::launch::async, [&n] { ++n; }); t.get(); return n; }
int q4(bool b) { int n = 0; std::thread t; if (b) t = std::thread([&n] { ++n; }); int v = n; if (b) t.join(); return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int q5(bool b) { int n = 0; std::thread t, u; t = std::thread([&n] { ++n; }); u = std::move(t); int v = n; u.join(); return v; } // expected-error {{'n' is used while the thread 'u' may be changing it [weavec-safe:thread-lent]}}
int q6() { int n = 0; std::optional<std::thread> t; t = std::thread([&n] { ++n; }); int v = n; t->join(); return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int q7() { int n = 0; std::optional<std::thread> t; t.emplace([&n] { ++n; }); int v = n; t->join(); return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int q8() { int n = 0; auto t = std::make_unique<std::thread>([&n] { ++n; }); int v = n; t->join(); return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int q9() { int n = 0; std::unique_ptr<std::thread> t; t = std::make_unique<std::thread>([&n] { ++n; }); int v = n; t->join(); return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
struct W { std::thread t; };
int qa() { int n = 0; W w; w.t = std::thread([&n] { ++n; }); int v = n; w.t.join(); return v; } // expected-error {{'n' is lent to a thread object that is kept where the rules stop following it [weavec-safe:escape]}} // expected-error {{'t' is a thread member, used outside the constructor and the destructor of a class with no lock [weavec-safe:lock-held]}} // expected-error {{a borrow of 'n' is stored in what 'operator=' keeps, which outlives it [weavec-safe:escape]}} // expected-error {{'t' is a thread member, used outside the constructor and the destructor of a class with no lock [weavec-safe:lock-held]}}
int qb() { int n = 0; std::array<std::thread, 2> w; w[0] = std::thread([&n] { ++n; }); int v = n; w[0].join(); return v; } // expected-error {{a borrow of 'n' is stored in what 'operator=' keeps, which outlives it [weavec-safe:escape]}} // expected-error {{'n' is used while the thread 'w' may be changing it [weavec-safe:thread-lent]}}
int qc() { int n = 0; std::vector<std::thread> w(2); w[0] = std::thread([&n] { ++n; }); int v = n; for (auto &t : w) if (t.joinable()) t.join(); return v; } // expected-error {{a borrow of 'n' is stored in what 'operator=' keeps, which outlives it [weavec-safe:escape]}} // expected-error {{'n' is used while the thread 'w' may be changing it [weavec-safe:thread-lent]}}
int qd() { int n = 0; std::thread w[2]; w[0] = std::thread([&n] { ++n; }); int v = n; w[0].join(); return v; } // expected-error {{'n' is lent to a thread object that is kept where the rules stop following it [weavec-safe:escape]}} // expected-error {{a borrow of 'n' is stored in what 'operator=' keeps, which outlives it [weavec-safe:escape]}}
int qe() { int n = 0; std::pair<std::thread, int> w; w.first = std::thread([&n] { ++n; }); int v = n; w.first.join(); return v; } // expected-error {{'n' is lent to a thread object that is kept where the rules stop following it [weavec-safe:escape]}} // expected-error {{a borrow of 'n' is stored in what 'operator=' keeps, which outlives it [weavec-safe:escape]}}
int qf() { int n = 0; std::vector<std::thread> w; w = [&] { std::vector<std::thread> x; x.emplace_back([&n] { ++n; }); return x; }(); int v = n; for (auto &t : w) t.join(); return v; } // expected-error {{'n' is shared with a thread, and 'int' is not safe to share [weavec-safe:thread-share]}} // expected-error {{what is returned may hold a borrow of 'n', and its type 'std::vector<std::thread>' does not show it [weavec-safe:escape]}}
int r0() { int n = 0; std::optional<std::thread> t(std::in_place, [&n] { ++n; }); int v = n; t->join(); return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int r1() { auto t = std::make_unique<std::thread>([] {}); t->join(); return 0; }
int r2() { auto t = std::make_unique<std::jthread>([n = 1] { (void)n; }); return 0; }
int r3() { int n = 0; { auto t = std::make_unique<std::jthread>([&n] { ++n; }); } return n; }
int r4() { int n = 0; auto t = std::make_unique<std::jthread>([&n] { ++n; }); t.reset(); return n; }
int r5() { auto t = std::make_shared<std::jthread>([n = 1] { (void)n; }); return 0; }
int r6() { int n = 0; auto t = std::make_shared<std::jthread>([&n] { ++n; }); int v = n; return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
struct F { int *n; void operator()() const { ++*n; } };
int r7() { int n = 0; auto t = std::make_unique<std::jthread>(F{&n}); int v = n; return v; } // expected-error {{'F{&n}' is copied into a thread, and 'F' can be changed by two threads at once [weavec-safe:thread-send]}}
struct G { int &n; void run() { ++n; } };
int r8() { int n = 0; G g{n}; auto t = std::make_unique<std::jthread>(&G::run, &g); int v = n; return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int r9() { int n = 0; std::pair<std::jthread, int> t([&n] { ++n; }, 1); int v = n; return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int s0() { int n = 0; { auto t = std::make_unique<std::thread>([&n] { ++n; }); t->join(); } return n; }

namespace pointers {
struct G { int &n; void run() { ++n; } };
int a() { int n = 0; G g{n}; std::jthread t(&G::run, &g); int v = n; return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int b() { int n = 0; G g{n}; std::jthread t([&g] { g.run(); }); int v = n; return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int c() { int n = 0; G g{n}; std::jthread t(&G::run, std::ref(g)); int v = n; return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int d() { int n = 0; G g{n}; std::jthread t(&G::run, g); int v = n; return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int e() { int n = 0; int &r = n; std::jthread t([&r] { ++r; }); int v = n; return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int f() { int n = 0; std::reference_wrapper<int> r(n); std::jthread t([&r] { ++r.get(); }); int v = n; return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int g() { int n = 0; int *p = &n; std::jthread t([&p] { ++*p; }); int v = n; return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int h() { int n = 0; auto w = [&n] { ++n; }; std::jthread t([&w] { w(); }); int v = n; return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
struct H { G g; }; 
int i() { int n = 0; H h{G{n}}; std::jthread t([&h] { h.g.run(); }); int v = n; return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int j() { int n = 0; G g{n}; auto t = std::make_unique<std::jthread>(&G::run, &g); g.n++; return 0; } // expected-error {{'g' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int k() { int n = 0; G g{n}; G *p = &g; std::jthread t([p] { p->run(); }); int v = n; return v; } // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
int l() { int n = 0; std::string_view s; std::function<void()> w = [&n] { ++n; }; std::jthread t([&w] { w(); }); int v = n; return v; } // expected-error {{'w' is a 'std::function<void ()>', which does not say what it captured, and is handed to a thread [weavec-safe:thread-send]}} // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}

}
