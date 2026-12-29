// RUN: %weavec_cxx %cxx_threads -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046 amendment 58: a local object with a lock needs none while no thread
// has it.
#include <future>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>
#include <vector>
struct Shared { std::mutex mutex; std::map<std::string, int> total; int n = 0; void add() { std::lock_guard l(mutex); ++n; } };
int run(const std::map<std::string, int> &m);
int a() { Shared s; s.total["x"] = 1; std::vector<std::thread> w; for (int i = 0; i < 3; ++i) w.emplace_back([&s] { std::lock_guard l(s.mutex); s.total["y"]++; }); for (auto &t : w) t.join(); return run(s.total); }
int b() { Shared s; std::vector<std::thread> w; for (int i = 0; i < 3; ++i) { s.n = i; w.emplace_back([&s] { std::lock_guard l(s.mutex); s.total["y"]++; }); } for (auto &t : w) t.join(); return 0; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int c() { Shared s; std::thread t([&s] { std::lock_guard l(s.mutex); ++s.n; }); int r = s.n; t.join(); return r; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int d() { Shared s; auto &m = s.total; std::thread t([&s] { std::lock_guard l(s.mutex); s.total["y"]++; }); int r = m["x"]; t.join(); return r; } // expected-error {{'m' points into 's.total' after a thread was given 's.total' [weavec-safe:stale-borrow]}}
int e() { Shared s; auto &m = s.total; m["x"] = 1; std::thread t([&s] { std::lock_guard l(s.mutex); s.total["y"]++; }); t.join(); return run(s.total); }
int f() { Shared s; std::thread t([&s] { std::lock_guard l(s.mutex); ++s.n; }); t.join(); std::thread u([&s] { std::lock_guard l(s.mutex); ++s.n; }); int r = s.n; u.join(); return r; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int g(bool x) { Shared s; std::thread t([&s] { std::lock_guard l(s.mutex); ++s.n; }); if (x) t.join(); int r = s.n; if (!x) t.join(); return r; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int h() { Shared s; { std::jthread t([&s] { std::lock_guard l(s.mutex); ++s.n; }); } return s.n; }
int i() { Shared s; auto x = std::async(std::launch::async, [&s] { std::lock_guard l(s.mutex); ++s.n; }); auto y = std::async(std::launch::async, [&s] { std::lock_guard l(s.mutex); ++s.n; }); x.get(); y.get(); return s.n; }
int j() { Shared s; auto x = std::async(std::launch::async, [&s] { std::lock_guard l(s.mutex); ++s.n; }); auto y = std::async(std::launch::async, [&s] { std::lock_guard l(s.mutex); ++s.n; }); x.get(); return s.n; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int k() { Shared s; std::thread t([&s] { ++s.n; }); t.join(); return s.n; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int l(Shared &s) { return s.n; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int m() { Shared s; Shared &r = s; std::thread t([&r] { std::lock_guard l(r.mutex); ++r.n; }); int v = s.n; t.join(); return v; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int n() { struct { std::mutex mutex; std::vector<int> all; } s; std::vector<std::jthread> w; for (int i = 0; i < 3; ++i) w.emplace_back([&s, i] { std::lock_guard l(s.mutex); s.all.push_back(i); }); w.clear(); int t = 0; for (int x : s.all) t += x; return t; }
int o() { struct { std::shared_mutex mutex; std::vector<int> all; } s; std::thread t([&] { std::unique_lock l(s.mutex); s.all.push_back(1); }); t.detach(); return 0; } // expected-error {{the thread 't' is detached while it holds a reference to 's' [weavec-safe:escape]}}
int p() { Shared s; std::thread t; { auto work = [&s] { std::lock_guard l(s.mutex); ++s.n; }; t = std::thread(work); } int v = s.n; t.join(); return v; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
struct Holds { std::vector<std::thread> all; ~Holds() { for (auto &t : all) t.join(); } };
int q() { Shared s; Holds h; h.all.emplace_back([&s] { std::lock_guard l(s.mutex); ++s.n; }); return s.n; } // expected-error {{'all' is a thread member, used outside the constructor and the destructor of a class with no lock [weavec-safe:lock-held]}} // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int r() { Shared s; std::thread t([&s] { std::lock_guard l(s.mutex); ++s.n; }); std::thread u = std::move(t); int v = s.n; u.join(); return v; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int r2() { Shared s; std::thread t([&s] { std::lock_guard l(s.mutex); ++s.n; }); std::vector<std::thread> u; u.push_back(std::move(t)); int v = s.n; for (auto &x : u) x.join(); return v; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int s1() { Shared s; for (int i = 0; i < 2; ++i) { std::thread t([&s] { std::lock_guard l(s.mutex); ++s.n; }); t.join(); s.n++; } return s.n; }
int s2() { Shared s; const int *p = &s.n; std::thread t([&s] { std::lock_guard l(s.mutex); ++s.n; }); t.join(); return *p; } // expected-error {{'p' points into 's.n' after a thread was given 's.n' [weavec-safe:stale-borrow]}}
int s3() { Shared s; for (auto &[k, v] : s.total) { std::jthread t([&s] { std::lock_guard l(s.mutex); s.total.clear(); }); t.join(); v++; } return 0; } // expected-error {{the loop over 's.total' continues after a thread was given 's.total' [weavec-safe:stale-borrow]}} // expected-error {{'[k, v]' points into 's.total' after a thread was given 's.total' [weavec-safe:stale-borrow]}}
int s4() { Shared s; auto look = [&s] { return s.n; }; std::thread t([&s] { std::lock_guard l(s.mutex); ++s.n; }); int v = look(); t.join(); return v; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
int s5() { Shared s; s.add(); return s.n; } // expected-error {{'n' is used without a lock on 'mutex' [weavec-safe:lock-held]}}
