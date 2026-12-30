// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendments 224 and 229: a callable in a struct, or in a container of
// them, holds what it captured, a reference that the function was given too.
#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
namespace w152t {
struct World;
using Event = std::function<void(World &)>;
using Job = std::function<void()>;
class Q {
  struct Entry { double when; Event event; };
  std::vector<Entry> events_;
  std::deque<Job> jobs_;
public:
  Event a1() { Entry next = std::move(events_.back()); events_.pop_back(); return std::move(next.event); }
  std::optional<Event> a2() { Entry next = std::move(events_.back()); events_.pop_back(); return std::move(next.event); }
  std::optional<Event> a3() { if (events_.empty()) return std::nullopt; std::optional<Event> out(std::move(events_.back().event)); events_.pop_back(); return out; }
  std::optional<Job> a4() { if (jobs_.empty()) return {}; Job job = std::move(jobs_.front()); jobs_.pop_front(); return job; }
  std::optional<Job> a5() { if (jobs_.empty()) return std::nullopt; auto job = std::move(jobs_.front()); jobs_.pop_front(); return std::optional<Job>(std::move(job)); }
  std::optional<Job> a6() { if (jobs_.empty()) return std::nullopt; auto job = std::make_optional(std::move(jobs_.front())); jobs_.pop_front(); return job; }
  std::optional<Entry> a7() { if (events_.empty()) return {}; Entry e = std::move(events_.back()); events_.pop_back(); return e; }
  std::pair<double, Event> a8() { Entry e = std::move(events_.back()); events_.pop_back(); return {e.when, std::move(e.event)}; }
  std::optional<Event> b1() { Entry next = std::move(events_.back()); events_.pop_back(); return std::optional<Event>(std::move(next.event)); }
  std::optional<Event> b2() { auto next = std::move(events_.back().event); events_.pop_back(); return std::move(next); }
};
std::optional<Job> c1() { int n = 0; return Job([&n] { ++n; }); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::optional<Job> c2() { int n = 0; Job j = [&n] { ++n; }; return std::move(j); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
struct E { int k; Job job; };
std::optional<Job> c3() { int n = 0; E e{1, [&n] { ++n; }}; return std::move(e.job); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::optional<Job> c4(int &n) { E e{1, [&n] { ++n; }}; return std::move(e.job); } // expected-error {{what is returned may hold a borrow of 'n', and its type 'std::optional<std::function<void ()>>' does not show it [weavec-safe:escape]}}
std::pair<int, Job> c5() { int n = 0; E e{1, [&n] { ++n; }}; return {e.k, std::move(e.job)}; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::pair<int, Job> c6() { int n = 0; E e{1, nullptr}; e.job = [&n] { ++n; }; return {e.k, std::move(e.job)}; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::optional<Job> c7(std::vector<E> &all) { int n = 0; E e = std::move(all.back()); e.job = [&n] { ++n; }; return std::move(e.job); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::optional<Job> c8(std::vector<E> &all) { int n = 0; all.push_back({1, [&n] { ++n; }}); E e = std::move(all.back()); all.pop_back(); return std::move(e.job); } // expected-error {{the lambda is kept by 'job' and captures 'n' by reference [weavec-safe:escape]}}
std::optional<Job> c9(E e) { return std::move(e.job); }
std::optional<Job> d1() { int n = 0; return c9(E{1, [&n] { ++n; }}); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::optional<Job> d2() { int n = 0; std::vector<E> all; all.push_back({1, [&n] { ++n; }}); E e = std::move(all.back()); return std::move(e.job); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
} // namespace w152t
namespace w174 {
using Job = std::function<void()>;
struct E { int k; Job job; };
Job a1(int &n) { return [&n] { ++n; }; } // expected-error {{the callable that is returned captures 'n' by reference, and its type does not show it [weavec-safe:escape]}}
Job a2(int &n) { Job j = [&n] { ++n; }; return j; } // expected-error {{the callable that is returned captures 'n' by reference, and its type does not show it [weavec-safe:escape]}}
Job a3(int &n) { E e{1, [&n] { ++n; }}; return std::move(e.job); } // expected-error {{the callable that is returned captures 'n' by reference, and its type does not show it [weavec-safe:escape]}}
std::optional<Job> a4(int &n) { E e{1, [&n] { ++n; }}; return std::move(e.job); } // expected-error {{what is returned may hold a borrow of 'n', and its type 'std::optional<std::function<void ()>>' does not show it [weavec-safe:escape]}}
std::optional<Job> a5(int &n) { E e{1, [&n] { ++n; }}; return e.job; } // expected-error {{what is returned may hold a borrow of 'n', and its type 'std::optional<std::function<void ()>>' does not show it [weavec-safe:escape]}}
std::optional<Job> a6(int &n) { Job j = [&n] { ++n; }; return std::move(j); } // expected-error {{what is returned may hold a borrow of 'n', and its type 'std::optional<std::function<void ()>>' does not show it [weavec-safe:escape]}}
std::optional<Job> a7(int &n) { Job j = [&n] { ++n; }; return j; } // expected-error {{what is returned may hold a borrow of 'n', and its type 'std::optional<std::function<void ()>>' does not show it [weavec-safe:escape]}}
std::pair<int, Job> a8(int &n) { Job j = [&n] { ++n; }; return {1, std::move(j)}; } // expected-error {{what is returned may hold a borrow of 'n', and its type 'std::pair<int, std::function<void ()>>' does not show it [weavec-safe:escape]}}
Job b1(Job f) { return f; }
Job b2(int &n, Job f) { f = [&n] { ++n; }; return f; } // expected-error {{the callable that is returned captures 'n' by reference, and its type does not show it [weavec-safe:escape]}}
Job b3(E e) { return e.job; }
Job b4(E &e) { return e.job; }
Job b5(std::vector<E> &v) { E e = std::move(v.back()); v.pop_back(); return std::move(e.job); }
std::optional<Job> b6(std::vector<E> &v) { E e = v.back(); return e.job; }
Job b7(E *e) { return e->job; }
struct Q { std::vector<E> all; Job pop() { E e = std::move(all.back()); all.pop_back(); return std::move(e.job); } std::vector<E> take() { return std::exchange(all, {}); } };
Job b8() { E e{1, [] {}}; return e.job; }
Job b9(int n) { E e{1, [n]() mutable { ++n; }}; return std::move(e.job); }
} // namespace w174
namespace w177 {
using Job = std::function<void()>;
struct E { int k; Job job; };
struct P { Job a; Job b; };
void a1(int &n, Job &out) { Job j = [&n] { ++n; }; out = j; } // expected-error {{'j' is kept by 'out' and captures 'n' by reference [weavec-safe:escape]}}
void a2(int &n, Job &out) { E e{1, [&n] { ++n; }}; out = e.job; } // expected-error {{'e.job' is kept by 'out' and holds a borrow of 'n' [weavec-safe:escape]}}
void a3(int &n, Job &out) { E e{1, [&n] { ++n; }}; out = std::move(e.job); } // expected-error {{'std::move(e.job)' is kept by 'out' and holds a borrow of 'n' [weavec-safe:escape]}}
void a4(int &n, E &out) { E e{1, [&n] { ++n; }}; out = e; } // expected-error {{the address of 'n' is kept by 'out', and 'a4' only borrows it [weavec-safe:escape]}}
struct H { Job kept; std::vector<Job> all;
  void b1(int &n) { E e{1, [&n] { ++n; }}; kept = e.job; } // expected-error {{'e.job' is kept by 'this->kept' and holds a borrow of 'n' [weavec-safe:escape]}}
  void b2(int &n) { E e{1, [&n] { ++n; }}; all.push_back(e.job); } // expected-error {{'e.job' is kept by 'this->all' and holds a borrow of 'n' [weavec-safe:escape]}}
  void b3(int &n) { E e{1, [&n] { ++n; }}; all.push_back(std::move(e.job)); } // expected-error {{'std::move(e.job)' is kept by 'this->all' and holds a borrow of 'n' [weavec-safe:escape]}}
  void b4(int &n) { E e{1, [&n] { ++n; }}; auto [k, j] = std::move(e); all.push_back(std::move(j)); } // expected-error {{'std::move(j)' is kept by 'this->all' and holds a borrow of 'n' [weavec-safe:escape]}}
  void b5(int &n) { Job j = [&n] { ++n; }; P p{j, j}; kept = p.b; } // expected-error {{'p.b' is kept by 'this->kept' and holds a borrow of 'n' [weavec-safe:escape]}}
  void b6(Job g) { P p{g, std::move(g)}; kept = p.b; }
  Job b7(int &n) { P p{nullptr, [&n] { ++n; }}; return p.b; } // expected-error {{the callable that is returned captures 'n' by reference, and its type does not show it [weavec-safe:escape]}}
  Job b8(int &n) { P p{nullptr, [&n] { ++n; }}; auto q = p; return q.b; } // expected-error {{the callable that is returned captures 'n' by reference, and its type does not show it [weavec-safe:escape]}}
};
} // namespace w177
namespace w178 {
using Job = std::function<void()>;
struct E { int k; Job job; };
struct Log { std::vector<std::string> lines; void add(const std::string &s) { lines.push_back(s); } };
struct Opt { std::string name; std::function<void(const std::string &)> set; };
// Locals that hold callables of references, used here.
int a1(int &n) { E e{1, [&n] { ++n; }}; e.job(); return n; }
int a2(int &n) { std::vector<E> v; v.push_back({1, [&n] { ++n; }}); v.push_back({2, [&n] { n += 2; }}); for (auto &e : v) e.job(); return n; }
int a3(Log &log) { std::vector<Opt> o{{"a", [&log](const std::string &s) { log.add(s); }}, {"b", [&log](const std::string &) { log.lines.clear(); }}}; for (const Opt &x : o) x.set(x.name); return static_cast<int>(log.lines.size()); }
int a4(Log &log) { std::map<std::string, Opt> o; o["a"] = {"a", [&log](const std::string &s) { log.add(s); }}; if (const auto it = o.find("a"); it != o.end()) it->second.set("x"); return 1; }
bool a5(std::string &out) { const std::vector<Opt> o{{"a", [&out](const std::string &s) { out = s; }}}; for (const auto &x : o) if (x.name == "a") { x.set("1"); return true; } return false; }
int a6(int &n) { E e{1, [&n] { ++n; }}; E f = e; E g = std::move(f); g.job(); std::swap(e, g); e.job(); return n; }
int a7(Log &log, const std::vector<std::string> &args) { auto o = std::vector<Opt>(); o.emplace_back("x", [&log](const std::string &s) { log.add(s); }); for (std::size_t i = 0; i + 1 < args.size(); ++i) for (auto &x : o) if (x.name == args[i]) x.set(args[i + 1]); return 1; }
void run(const E &e) { e.job(); }
void runv(const std::vector<E> &v) { for (auto &e : v) e.job(); }
int a8(int &n) { E e{1, [&n] { ++n; }}; run(e); run({2, [&n] { ++n; }}); runv({e, e}); return n; }
struct Parser { std::vector<Opt> opts; void add(std::string n, std::function<void(const std::string &)> f) { opts.push_back({std::move(n), std::move(f)}); } void parse(const std::string &s) { for (auto &o : opts) o.set(s); } };
int a9(Log &log) { Parser p; p.add("a", [&log](const std::string &s) { log.add(s); }); p.parse("q"); return 1; }
int b1(Log &log) { auto p = std::make_unique<Parser>(); p->add("a", [&log](const std::string &s) { log.add(s); }); p->parse("q"); return 1; }
std::optional<int> b2(int &n) { std::optional<E> e; e = E{1, [&n] { ++n; }}; e->job(); return n; }
E b3(Job f) { E e{1, std::move(f)}; return e; }
Job b4(Job f) { E e{1, std::move(f)}; return std::move(e.job); }
struct T { std::vector<E> all; void add(E e) { all.push_back(std::move(e)); } void put(int k, Job f) { E e{k, std::move(f)}; all.push_back(std::move(e)); } E take() { E e = std::move(all.back()); all.pop_back(); return e; } int run() { while (!all.empty()) { E e = std::move(all.back()); all.pop_back(); e.job(); } return 1; } };
int b5(int &n) { T t; t.add({1, [&n] { ++n; }}); t.put(2, [&n] { ++n; }); E e = t.take(); e.job(); return t.run() + n; }
E b6(int &n) { T t; t.add({1, [&n] { ++n; }}); return t.take(); } // expected-error {{what is returned may hold a borrow of 'n', and its type 'w178::E' does not show it [weavec-safe:escape]}}
Job b7(int &n) { T t; t.put(1, [&n] { ++n; }); E e = t.take(); return e.job; } // expected-error {{the callable that is returned captures 'n' by reference, and its type does not show it [weavec-safe:escape]}}
void b8(T &t, int &n) { t.put(1, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'put' keeps and captures 'n' by reference [weavec-safe:escape]}}
void b9(T &t, int &n) { E e{1, [&n] { ++n; }}; t.add(e); } // expected-error {{the address of 'n' is kept by what 'add' keeps, and 'b9' only borrows it [weavec-safe:escape]}}
void c1(T &t, int &n) { E e{1, [&n] { ++n; }}; t.add(std::move(e)); } // expected-error {{the address of 'n' is kept by what 'add' keeps, and 'c1' only borrows it [weavec-safe:escape]}}
void c2(T &t, int &n) { T u; u.put(1, [&n] { ++n; }); t.add(u.take()); } // expected-error {{the address of 'n' is kept by what 'add' keeps, and 'c2' only borrows it [weavec-safe:escape]}}
T c3(int &n) { T u; u.put(1, [&n] { ++n; }); return u; } // expected-error {{what is returned may hold a borrow of 'n', and its type 'w178::T' does not show it [weavec-safe:escape]}}
std::unique_ptr<E> c4(int &n) { return std::make_unique<E>(E{1, [&n] { ++n; }}); } // expected-error {{the lambda is kept by 'job' and captures 'n' by reference [weavec-safe:escape]}}
} // namespace w178
namespace w179 {
using Job = std::function<void()>;
struct E { int k; Job job; };
struct T { std::vector<E> all; void add(E e) { all.push_back(std::move(e)); } void put(int k, Job f) { E e{k, std::move(f)}; all.push_back(std::move(e)); } E take() { E e = std::move(all.back()); all.pop_back(); return e; } };
E b6() { int n = 0; T t; t.add({1, [&n] { ++n; }}); return t.take(); } // expected-error {{'t.take()' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
void c2(T &t) { int n = 0; T u; u.put(1, [&n] { ++n; }); t.add(u.take()); } // expected-error {{a borrow of 'n' is stored in what 'add' keeps, which outlives it [weavec-safe:escape]}}
T c3() { int n = 0; T u; u.put(1, [&n] { ++n; }); return u; } // expected-error {{'u' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
T c4() { int n = 0; T u; u.put(1, [&n] { ++n; }); return std::move(u); } // expected-error {{'std::move(u)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
T c5() { int n = 0; T u; u.all.push_back({1, [&n] { ++n; }}); return u; } // expected-error {{'u' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
T c6(int &n) { T u; u.all.push_back({1, [&n] { ++n; }}); return u; } // expected-error {{what is returned may hold a borrow of 'n', and its type 'w179::T' does not show it [weavec-safe:escape]}}
T c7(int &n) { E e{1, [&n] { ++n; }}; T u; u.all.push_back(e); return u; } // expected-error {{what is returned may hold a borrow of 'n', and its type 'w179::T' does not show it [weavec-safe:escape]}}
E c8(int &n) { E e{1, [&n] { ++n; }}; return e; } // expected-error {{what is returned may hold a borrow of 'n', and its type 'w179::E' does not show it [weavec-safe:escape]}}
E c9(int &n) { E e; e.job = [&n] { ++n; }; return e; } // expected-error {{what is returned may hold a borrow of 'n', and its type 'w179::E' does not show it [weavec-safe:escape]}}
E d1(int &n) { E e{1, [&n] { ++n; }}; E f = e; return f; } // expected-error {{what is returned may hold a borrow of 'n', and its type 'w179::E' does not show it [weavec-safe:escape]}}
E d2(int &n) { return E{1, [&n] { ++n; }}; } // expected-error {{the lambda is kept by 'job' and captures 'n' by reference [weavec-safe:escape]}}
E d3(int &n) { return {1, [&n] { ++n; }}; } // expected-error {{the lambda is kept by 'job' and captures 'n' by reference [weavec-safe:escape]}}
std::pair<int, E> d4(int &n) { E e{1, [&n] { ++n; }}; return {1, e}; } // expected-error {{what is returned may hold a borrow of 'n', and its type 'std::pair<int, w179::E>' does not show it [weavec-safe:escape]}}
std::vector<E> d5(int &n) { E e{1, [&n] { ++n; }}; return {e}; } // expected-error {{what is returned may hold a borrow of 'n', and its type 'std::vector<w179::E>' does not show it [weavec-safe:escape]}}
std::vector<E> d6(int &n) { std::vector<E> v; v.push_back(E{1, [&n] { ++n; }}); return v; } // expected-error {{what is returned may hold a borrow of 'n', and its type 'std::vector<w179::E>' does not show it [weavec-safe:escape]}}
} // namespace w179
namespace w181 {
using Job = std::function<void()>;
struct E { int k; Job job; };
struct T { std::vector<E> all; void add(E e) { all.push_back(std::move(e)); } void put(int k, Job f) { E e{k, std::move(f)}; all.push_back(std::move(e)); } E take() { E e = std::move(all.back()); all.pop_back(); return e; } const E &top() const { return all.back(); } };
void a1(T &t) { int n = 0; T u; u.put(1, [&n] { ++n; }); t.add(u.take()); } // expected-error {{a borrow of 'n' is stored in what 'add' keeps, which outlives it [weavec-safe:escape]}}
void a2(std::vector<E> &t) { int n = 0; T u; u.put(1, [&n] { ++n; }); t.push_back(u.take()); } // expected-error {{a borrow of 'n' is stored in 't', which outlives it [weavec-safe:escape]}}
void a3(E &t) { int n = 0; T u; u.put(1, [&n] { ++n; }); t = u.take(); } // expected-error {{a borrow of 'n' is stored in 't', which outlives it [weavec-safe:escape]}}
void a4(E &t) { int n = 0; T u; u.put(1, [&n] { ++n; }); t = u.top(); } // expected-error {{a borrow of 'n' is stored in 't', which outlives it [weavec-safe:escape]}}
void a5(T &t) { int n = 0; T u; u.put(1, [&n] { ++n; }); t.add(u.top()); } // expected-error {{a borrow of 'n' is stored in what 'add' keeps, which outlives it [weavec-safe:escape]}}
void a6(T &t) { int n = 0; T u; u.put(1, [&n] { ++n; }); E e = u.take(); t.add(e); } // expected-error {{a borrow of 'n' is stored in what 'add' keeps, which outlives it [weavec-safe:escape]}}
void a7(Job &t) { int n = 0; T u; u.put(1, [&n] { ++n; }); t = u.take().job; } // expected-error {{a borrow of 'n' is stored in 't', which outlives it [weavec-safe:escape]}}
void a8(T &t) { int n = 0; T u; u.put(1, [&n] { ++n; }); t.all = u.all; } // expected-error {{a borrow of 'n' is stored in 't.all', which outlives it [weavec-safe:escape]}}
void a9(T &t) { int n = 0; T u; u.put(1, [&n] { ++n; }); t = u; } // expected-error {{a borrow of 'n' is stored in 't', which outlives it [weavec-safe:escape]}}
void b1(T &t) { int n = 0; T u; u.put(1, [&n] { ++n; }); std::swap(t, u); } // expected-error {{a borrow of 'n' is stored in 't', which outlives it [weavec-safe:escape]}}
void b2(T &t) { T u; u.put(1, [] {}); t.add(u.take()); t = u; }
void b3(T &t, Job j) { T u; u.put(1, j); t.add(u.take()); t.add(u.top()); }
void b4(T &t, T &o) { t.add(o.take()); t.add(o.top()); }
E mk(Job j) { return {1, j}; }
void b5(T &t) { int n = 0; t.add(mk([&n] { ++n; })); } // expected-error {{the lambda is kept by what 'mk' keeps and captures 'n' by reference [weavec-safe:escape]}}
void b6(T &t) { t.add(mk([n = 1] { (void)n; })); }
E mk2(T &t) { return t.take(); }
void b7(T &t) { int n = 0; T u; u.put(1, [&n] { ++n; }); t.add(mk2(u)); } // expected-error {{a borrow of 'n' is stored in what 'add' keeps, which outlives it [weavec-safe:escape]}}
E mk3(const T &t) { return t.all[0]; }
void b8(T &t) { int n = 0; T u; u.put(1, [&n] { ++n; }); t.add(mk3(u)); } // expected-error {{a borrow of 'n' is stored in what 'add' keeps, which outlives it [weavec-safe:escape]}}
} // namespace w181
namespace w182 {
struct S2 { std::function<void()> f; std::string s; int n = 0; };
std::unique_ptr<S2> b1(int &k) { auto s = std::make_unique<S2>(); s->f = [&] { ++k; }; return s; } // expected-error {{what is returned may hold a borrow of 'k', and its type 'std::unique_ptr<w182::S2>' does not show it [weavec-safe:escape]}}
std::unique_ptr<S2> g() { int n = 0; return b1(n); }
void h(std::vector<std::unique_ptr<S2>> &v) { int n = 0; v.push_back(b1(n)); }
} // namespace w182
