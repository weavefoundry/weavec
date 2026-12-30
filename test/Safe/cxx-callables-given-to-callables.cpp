// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 243: middleware: a callable that is given to a hidden one
// is in what that returns, which is of the whole of what may change.
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>

namespace n1 {
// middleware, event bus, pipelines
struct Request { std::string path; std::string user; };
struct Response { int status = 200; std::string body; };
using Handler = std::function<Response(const Request &)>;
using Middleware = std::function<Handler(Handler)>;
Handler logging(Handler next, std::vector<std::string> &log WEAVEC_LIFETIMEBOUND) {
  return [next = std::move(next), &log](const Request &r) { log.push_back(r.path); return next(r); };
}
Handler auth(Handler next) { return [next = std::move(next)](const Request &r) { return r.user.empty() ? Response{401, "no"} : next(r); }; }
Handler chain(Handler h, const std::vector<Middleware> &all) { for (auto it = all.rbegin(); it != all.rend(); ++it) h = (*it)(std::move(h)); return h; }
class Router {
public:
  Router &get(std::string path, Handler h) { routes_[std::move(path)] = std::move(h); return *this; }
  Response run(const Request &r) const { auto it = routes_.find(r.path); return it == routes_.end() ? Response{404, ""} : it->second(r); }
private:
  std::map<std::string, Handler> routes_;
};
int serve() {
  int hits = 0; std::vector<std::string> log;
  Router router;
  router.get("/", [&hits](const Request &) { ++hits; return Response{200, "hi"}; }).get("/me", auth([](const Request &r) { return Response{200, r.user}; }));
  router.get("/log", logging([](const Request &) { return Response{}; }, log));
  Response a = router.run({"/", ""}); Response b = router.run({"/me", "x"}); router.run({"/log", ""});
  Handler c = chain([&hits](const Request &) { ++hits; return Response{}; }, {[](Handler h) { return auth(std::move(h)); }});
  c({"/", "u"});
  return a.status + b.status + hits + (int)log.size();
}
Handler bad1() { std::vector<std::string> log; return logging([](const Request &) { return Response{}; }, log); } // expected-error {{what is returned points into 'log', which does not outlive the function [weavec-safe:escape]}}
Handler bad2() { int hits = 0; return auth([&hits](const Request &) { ++hits; return Response{}; }); } // expected-error {{what is returned points into 'hits', which does not outlive the function [weavec-safe:escape]}}
void bad3(Router &r) { int hits = 0; r.get("/", [&hits](const Request &) { ++hits; return Response{}; }); } // expected-error {{the lambda is kept by what 'get' keeps and captures 'hits' by reference [weavec-safe:escape]}}
void bad4(Router &r) { std::vector<std::string> log; r.get("/", logging([](const Request &) { return Response{}; }, log)); } // expected-error {{'logging([](const Request &) { return ...' is kept by what 'get' keeps and holds a borrow of 'log' [weavec-safe:escape]}}
Handler bad5() { int hits = 0; return chain([&hits](const Request &) { ++hits; return Response{}; }, {}); } // expected-error {{what is returned points into 'hits', which does not outlive the function [weavec-safe:escape]}}
template <class T> class Stream {
public:
  using Pull = std::function<std::optional<T>()>;
  explicit Stream(Pull p) : pull_(std::move(p)) {}
  template <class Fn> auto map(Fn fn) && { using R = decltype(fn(std::declval<T>())); return Stream<R>([pull = std::move(pull_), fn = std::move(fn)]() mutable -> std::optional<R> { auto v = pull(); if (!v) return std::nullopt; return fn(std::move(*v)); }); }
  template <class Fn> Stream filter(Fn fn) && { return Stream([pull = std::move(pull_), fn = std::move(fn)]() mutable -> std::optional<T> { while (auto v = pull()) if (fn(*v)) return v; return std::nullopt; }); }
  std::vector<T> collect() { std::vector<T> out; while (auto v = pull_()) out.push_back(std::move(*v)); return out; }
private:
  Pull pull_;
};
Stream<int> count(int n) { return Stream<int>([i = 0, n]() mutable -> std::optional<int> { return i < n ? std::optional<int>(i++) : std::nullopt; }); }
std::vector<int> pipe() { int seen = 0; return count(10).filter([&seen](int v) { ++seen; return v % 2 == 0; }).map([](int v) { return v * v; }).collect(); }
Stream<int> badp() { int seen = 0; return count(10).filter([&seen](int v) { ++seen; return v % 2 == 0; }); } // expected-error {{the value holds a borrow of 'seen' and is returned [weavec-safe:escape]}}
Stream<int> badq() { int seen = 0; return count(10).map([&seen](int v) { ++seen; return v; }); } // expected-error {{the value holds a borrow of 'seen' and is returned [weavec-safe:escape]}}
} // namespace n1
namespace n2 {
using F = std::function<void()>;
using Wrap = std::function<F(F)>;
F again(F f) { return [f = std::move(f)] { f(); f(); }; }
static std::vector<F> &saved(); 
struct Keep { std::vector<F> all; };
F a1(const Wrap &w) { int n = 0; return w([&n] { ++n; }); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
void a2(const Wrap &w) { int n = 0; F f = w([&n] { ++n; }); f(); }
void a3(const Wrap &w, F &out) { int n = 0; out = w([&n] { ++n; }); } // expected-error {{'w([&n] { ++n; })' is kept by 'out' and holds a borrow of 'n' [weavec-safe:escape]}}
void a4(const Wrap &w) { F f; { int n = 0; f = w([&n] { ++n; }); } f(); } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void b1() { Keep k; Wrap w = [&k](F f) { k.all.push_back(f); return f; }; w([] {}); } // expected-error {{the lambda keeps its parameter 1, and nothing that calls it through 'std::function<std::function<void ()> (std::function<void ()>)>' sees that [weavec-safe:escape]}}
void b2() { Wrap w = [](F f) -> F { return [f] { f(); }; }; { int n = 0; w([&n] { ++n; })(); } }
void b3() { Wrap w = again; int n = 0; w([&n] { ++n; })(); }
static F both(Keep &k, F f) { k.all.push_back(f); return f; }
void b4(Keep &k) { std::function<F(Keep &, F)> w = both; w(k, [] {}); } // expected-error {{'both' keeps its parameter 2, and nothing that calls it through 'std::function<std::function<void ()> (n2::Keep &, std::function<void ()>)>' sees that [weavec-safe:escape]}}
void b5(Keep &k) { F (*w)(Keep &, F) = both; w(k, [] {}); } // expected-error {{'both' keeps its parameter 2, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
F b6(F (*w)(F)) { int n = 0; return w([&n] { ++n; }); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
void b7(F (*w)(F)) { int n = 0; w([&n] { ++n; })(); }
void b8() { b7(again); }
F c1(F h, const std::vector<Wrap> &all) { for (const Wrap &w : all) h = w(std::move(h)); return h; }
F c2(F h, const std::vector<Wrap> &all) { for (auto it = all.rbegin(); it != all.rend(); ++it) h = (*it)(std::move(h)); return h; }
void d1() { int n = 0; F f = c1([&n] { ++n; }, {again, [](F g) { return again(std::move(g)); }}); f(); }
F d2() { int n = 0; return c1([&n] { ++n; }, {again}); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
F d3() { int n = 0; return c1([] {}, {[&n](F g) -> F { return [&n, g] { ++n; g(); }; }}); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}} // expected-error {{the callable that is returned captures 'n' by reference, and its type does not show it [weavec-safe:escape]}}
F d4() { int n = 0; return c2([] {}, {[&n](F g) -> F { ++n; return g; }}); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
void d5() { std::vector<Wrap> ws; int n = 0; { int m = 0; ws.push_back([&m](F g) -> F { return [&m, g] { ++m; g(); }; }); } F f = c1([&n] { ++n; }, ws); f(); } // expected-error {{'ws' points into 'm', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{the callable that is returned captures 'm' by reference, and its type does not show it [weavec-safe:escape]}}
F d6(const std::vector<Wrap> &ws) { return c1([] {}, ws); }
struct App { std::vector<Wrap> ws; F h; void use(Wrap w) { ws.push_back(std::move(w)); } F build() const { return c1(h, ws); } void run() const { build()(); } };
void e1() { App a; int n = 0; a.h = [&n] { ++n; }; a.use(again); a.run(); }
F e2() { App a; int n = 0; a.h = [&n] { ++n; }; a.use(again); return a.build(); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
F e3() { App a; a.h = [] {}; a.use(again); return a.build(); }
} // namespace n2
namespace n3 {
using F = std::function<int()>;
F a1(std::vector<int> &v WEAVEC_LIFETIMEBOUND) { return [&v] { v.push_back(1); return v[0]; }; }
F a2(std::vector<int> &v WEAVEC_LIFETIMEBOUND) { return [&x = v[0]] { return x; }; } // expected-error {{the callable that is returned captures 'v' by reference, and its type does not show it [weavec-safe:escape]}}
F a3(const std::vector<int> &v WEAVEC_LIFETIMEBOUND) { return [&x = v[0]] { return x; }; }
F a4(std::vector<int> &v WEAVEC_LIFETIMEBOUND);
F a5(const std::vector<int> &v WEAVEC_LIFETIMEBOUND);
int b1() { std::vector<int> v{1}; F f = a1(v); f(); v.push_back(2); return f(); }
int b3() { std::vector<int> v{1}; F f = a3(v); v.push_back(2); return f(); } // expected-error {{'f' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b4() { std::vector<int> v{1}; F f = a4(v); v.push_back(2); return f(); }
int b5() { std::vector<int> v{1}; F f = a5(v); v.push_back(2); return f(); } // expected-error {{'f' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
F b6() { std::vector<int> v{1}; return a1(v); } // expected-error {{what is returned points into 'v', which does not outlive the function [weavec-safe:escape]}}
int b7() { F f; { std::vector<int> v{1}; f = a1(v); } return f(); } // expected-error {{'f' points into 'v', whose lifetime has ended [weavec-safe:stale-borrow]}}
int b8() { std::vector<int> v{1}; F f = a3(v); F g = a1(v); g(); return f(); } // expected-error {{'f' was taken from 'v' before the call of 'g', which may change what 'g' holds, 'v' [weavec-safe:stale-borrow]}}
int b9() { std::vector<int> v{1}; F f = a1(v); F g = a1(v); g(); return f(); }
struct R { std::vector<F> fs; void add(F f) { fs.push_back(std::move(f)); } int run() const { int s = 0; for (auto &f : fs) s += f(); return s; } };
int c1() { std::vector<int> v{1}; R r; r.add(a1(v)); r.add(a4(v)); r.run(); v.push_back(3); return r.run(); }
int c3() { std::vector<int> v{1}; R r; r.add(a3(v)); v.push_back(1); return r.run(); } // expected-error {{'r' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
using W = std::function<F(F)>;
F c(F h, const std::vector<W> &all) { for (auto it = all.rbegin(); it != all.rend(); ++it) h = (*it)(std::move(h)); return h; }
template <class Fn> F tw(Fn w) { F h = w([] { return 1; }); return w(std::move(h)); }
F tws(const W &w) { F h = w([] { return 1; }); return w(std::move(h)); }
int d1() { std::vector<int> v{1}; F f = tws([&v](F g) -> F { v.push_back(1); return [&x = v[0], g] { return x + g(); }; }); return f(); } // expected-error {{what the lambda returns refers to 'v', which it changes each time that 'tws' calls it [weavec-safe:stale-borrow]}} // expected-error {{the callable that is returned captures 'v' by reference, and its type does not show it [weavec-safe:escape]}}
int d2() { std::vector<int> v{1}; F f = tw([&v](F g) -> F { v.push_back(1); return [&x = v[0], g] { return x + g(); }; }); return f(); } // expected-error {{what the lambda returns refers to 'v', which it changes each time that 'tw' calls it [weavec-safe:stale-borrow]}} // expected-error {{the lambda is kept by what 'tw' keeps and captures 'v' by reference [weavec-safe:escape]}} // expected-error {{the callable that is returned captures 'v' by reference, and its type does not show it [weavec-safe:escape]}}
int d3() { std::vector<int> v{1}; F f = c([] { return 1; }, {[&v](F g) -> F { v.push_back(1); return [&x = v[0], g] { return x + g(); }; }, [&v](F g) -> F { v.push_back(1); return [&x = v[0], g] { return x + g(); }; }}); return f(); } // expected-error {{one lambda that 'c' calls returns a view of 'v', which another changes [weavec-safe:call-alias]}} // expected-error {{the callable that is returned captures 'v' by reference, and its type does not show it [weavec-safe:escape]}} // expected-error {{the callable that is returned captures 'v' by reference, and its type does not show it [weavec-safe:escape]}}
} // namespace n3
