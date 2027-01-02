// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 249: every way in which a body may change a `thread_local`
// (a destructor, a conversion, a default member initializer, a recursion), and
// every way in which a call may be given a borrow into one (a member, a view, a
// captured reference).
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
namespace hidden {
static thread_local std::vector<std::string> g;
static thread_local std::vector<int> other;
// destructors, constructors, conversions, operators
struct D { ~D() { g.clear(); } };
struct C { C() { g.clear(); } };
struct M { D d; };
struct K { int n = 0; K() = default; K(const K &) { g.clear(); } };
struct N { int id = next(); static int next() { g.clear(); return 1; } };
struct Q { operator int() const { g.clear(); return 1; } };
struct V { virtual ~V() = default; virtual void f() {} };
struct W : V { void f() override { g.clear(); } };
void m1() { D d; } void m2() { C c; } void m3() { M m; } void m4() { K a; K b = a; } void m5() { N n; } int m6() { Q q; return q; }
void m7(V &v) { v.f(); } void m8(D) {} void m9(std::function<void()> f) { f(); } void m10(void (*f)()) { f(); }
void m11() { std::vector<K> v(2); v.push_back(K{}); } void m12() { std::unique_ptr<V> p; p.reset(); }
void m13(int n) { if (n > 0) m13(n - 1); else g.clear(); }
void p2(int n); void p1(int n) { if (n) p2(n - 1); } void p2(int n) { if (n) p1(n - 1); g.clear(); }
void m14() { auto f = [] { g.clear(); }; f(); } void m15() { auto f = [](auto x) { g.clear(); return x; }; f(1); }
void m16() { std::vector<int> v{1}; std::for_each(v.begin(), v.end(), [](int) { g.clear(); }); }
void m17() { std::optional<D> d; d.emplace(); } void m18() { g = {}; } void m19() { std::swap(g, *std::make_unique<std::vector<std::string>>()); }
void m20() { auto &r = g; r.clear(); } void m21(std::vector<std::string> &r) { r.clear(); } void m22() { m21(g); }
void m23() { auto *r = &g; r->clear(); } void m24() { std::vector<std::string> l = std::move(g); } void m25() { g[0] = "x"; } void m26() { g[0] += "x"; }
template <typename T> void m27(T t) { g.clear(); (void)t; } void m28() { throw 1; } void m29() { try { m28(); } catch (int) { g.clear(); } }
void ok1() { other.push_back(1); } int ok2(int a) { return a * 2; } void ok3() { std::vector<std::string> l; l.push_back("x"); std::sort(l.begin(), l.end()); }
#define CASE(n, ...) std::size_t t##n() { const std::string &s = g[0]; __VA_ARGS__; return s.size(); }
CASE(1, m1()) // expected-error {{'s' points into the global 'g', which the call to 'm1' may change [weavec-safe:stale-borrow]}}
CASE(2, m2()) // expected-error {{'s' points into the global 'g', which the call to 'm2' may change [weavec-safe:stale-borrow]}}
CASE(3, m3()) // expected-error {{'s' points into the global 'g', which the call to 'm3' may change [weavec-safe:stale-borrow]}}
CASE(4, m4()) // expected-error {{'s' points into the global 'g', which the call to 'm4' may change [weavec-safe:stale-borrow]}}
CASE(5, m5()) // expected-error {{'s' points into the global 'g', which the call to 'm5' may change [weavec-safe:stale-borrow]}}
CASE(6, m6()) // expected-error {{'s' points into the global 'g', which the call to 'm6' may change [weavec-safe:stale-borrow]}}
CASE(7, W w; m7(w)) // expected-error {{'s' points into the global 'g', which the call to 'm7' may change [weavec-safe:stale-borrow]}}
CASE(8, m8(D{})) // expected-error {{'s' points into the global 'g', which the call to '~D' may change [weavec-safe:stale-borrow]}}
CASE(9, m9([] { g.clear(); })) // expected-error {{'s' points into the global 'g', which the call to 'function' may change [weavec-safe:stale-borrow]}}
CASE(10, m10([] { g.clear(); })) // expected-error {{'s' points into the global 'g', which the call to 'm10' may change [weavec-safe:stale-borrow]}}
CASE(11, m11()) // expected-error {{'s' points into the global 'g', which the call to 'm11' may change [weavec-safe:stale-borrow]}}
CASE(12, m12()) // expected-error {{'s' points into the global 'g', which the call to 'm12' may change [weavec-safe:stale-borrow]}}
CASE(13, m13(2)) // expected-error {{'s' points into the global 'g', which the call to 'm13' may change [weavec-safe:stale-borrow]}}
CASE(14, m14()) // expected-error {{'s' points into the global 'g', which the call to 'm14' may change [weavec-safe:stale-borrow]}}
CASE(15, m15()) // expected-error {{'s' points into the global 'g', which the call to 'm15' may change [weavec-safe:stale-borrow]}}
CASE(16, m16()) // expected-error {{'s' points into the global 'g', which the call to 'm16' may change [weavec-safe:stale-borrow]}}
CASE(17, m17()) // expected-error {{'s' points into the global 'g', which the call to 'm17' may change [weavec-safe:stale-borrow]}}
CASE(18, m18()) // expected-error {{'s' points into the global 'g', which the call to 'm18' may change [weavec-safe:stale-borrow]}}
CASE(19, m19()) // expected-error {{'s' points into the global 'g', which the call to 'm19' may change [weavec-safe:stale-borrow]}}
CASE(20, m20()) // expected-error {{'s' points into the global 'g', which the call to 'm20' may change [weavec-safe:stale-borrow]}}
CASE(21, m21(g)) // expected-error {{'s' points into the global 'g', which the call to 'm21' may change [weavec-safe:stale-borrow]}}
CASE(22, m22()) // expected-error {{'s' points into the global 'g', which the call to 'm22' may change [weavec-safe:stale-borrow]}}
CASE(23, m23()) // expected-error {{'s' points into the global 'g', which the call to 'm23' may change [weavec-safe:stale-borrow]}}
CASE(24, m24()) // expected-error {{'s' points into the global 'g', which the call to 'm24' may change [weavec-safe:stale-borrow]}}
CASE(25, m25())
CASE(26, m26())
CASE(27, m27(1)) // expected-error {{'s' points into the global 'g', which the call to 'm27' may change [weavec-safe:stale-borrow]}}
CASE(28, m29()) // expected-error {{'s' points into the global 'g', which the call to 'm29' may change [weavec-safe:stale-borrow]}}
CASE(29, p1(2)) // expected-error {{'s' points into the global 'g', which the call to 'p1' may change [weavec-safe:stale-borrow]}}
CASE(30, p2(2)) // expected-error {{'s' points into the global 'g', which the call to 'p2' may change [weavec-safe:stale-borrow]}}
CASE(31, ok1())
CASE(32, (void)ok2(1))
CASE(33, ok3())
CASE(34, D d) // expected-error {{'s' points into the global 'g', which the call to 'D' may change [weavec-safe:stale-borrow]}}
CASE(35, { D d; }) // expected-error {{'s' points into the global 'g', which the call to 'D' may change [weavec-safe:stale-borrow]}}
CASE(36, (void)N{}) // expected-error {{'s' points into the global 'g', which the call to 'N' may change [weavec-safe:stale-borrow]}}
CASE(37, for (int i = 0; i < 3; ++i) ok1())
} // namespace hidden
namespace given {
// aliasing through what a function is given: the arguments that lead there
struct Row { std::string name; std::vector<int> cells; };
struct Db { std::vector<Row> rows; std::map<std::string, Row> by; std::string last; };
Db &db() { thread_local Db d; return d; }
static thread_local Db d2;
void wipe() { db().rows.clear(); } void wipe2() { d2.rows.clear(); } void touch() { d2.last = "x"; }
std::size_t a1(const Row &r) { wipe2(); return r.name.size(); }
std::size_t a2(const std::vector<int> &c) { wipe2(); return c.size(); }
std::size_t a3(std::string_view v) { touch(); return v.size(); }
std::size_t a4(const Row *r) { wipe2(); return r == nullptr ? 0 : r->name.size(); }
struct Ref { const Row &row; std::size_t size() const { wipe2(); return row.name.size(); } };
std::size_t a5(Ref r) { return r.size(); }
std::size_t a6(const std::vector<Row> &rows) { wipe2(); return rows.size(); }
std::size_t a7(const Db &d) { wipe2(); return d.rows.size(); }
std::size_t a8(Db &d) { wipe2(); d.rows.push_back({}); return d.rows.size(); }
std::size_t a9(const std::string &last) { wipe2(); return last.size(); }
std::size_t c1() { return a1(d2.rows[0]); } // expected-error {{'a1' may change the global 'd2', which 'd2.rows[0]' points into [weavec-safe:call-alias]}}
std::size_t c2() { return a2(d2.rows[0].cells); } // expected-error {{'a2' may change the global 'd2', which 'd2.rows[0].cells' points into [weavec-safe:call-alias]}}
std::size_t c3() { return a3(d2.rows[0].name); }
std::size_t c4() { return a4(&d2.rows[0]); } // expected-error {{'a4' may change the global 'd2', which '&d2.rows[0]' points into [weavec-safe:call-alias]}}
std::size_t c5() { return a5({d2.rows[0]}); } // expected-error {{'a5' may change the global 'd2', which '{d2.rows[0]}' points into [weavec-safe:call-alias]}}
std::size_t c6() { return Ref{d2.rows[0]}.size(); } // expected-error {{'size' may change the global 'd2', which 'Ref{d2.rows[0]}' points into [weavec-safe:call-alias]}}
std::size_t c7() { return a6(d2.rows); } // expected-error {{'a6' may change the global 'd2', which 'd2.rows' is, or is a part of [weavec-safe:call-alias]}}
std::size_t c8() { return a7(d2); } // expected-error {{'a7' may change the global 'd2', which 'd2' is, or is a part of [weavec-safe:call-alias]}}
std::size_t c9() { return a8(d2); } // expected-error {{'a8' may change the global 'd2', which 'd2' is, or is a part of [weavec-safe:call-alias]}}
std::size_t c10() { return a9(d2.last); }
std::size_t c11() { return a3(d2.last); } // expected-error {{'a3' may change the global 'd2', which 'd2.last' points into [weavec-safe:call-alias]}}
std::size_t c12() { auto it = d2.by.find("x"); if (it == d2.by.end()) return 0; return a1(it->second); }
std::size_t c13() { for (const Row &r : d2.rows) if (a1(r) > 3) return 1; return 0; } // expected-error {{'a1' may change the global 'd2', which 'r' points into [weavec-safe:call-alias]}}
std::size_t c14() { std::size_t n = 0; for (const auto &[k, r] : d2.by) n += a1(r) + k.size(); return n; }
std::size_t c15() { const Row r = d2.rows[0]; return a1(r); }
std::size_t c16() { const std::optional<Ref> r = Ref{d2.rows[0]}; return r->size(); } // expected-error {{'size' may change the global 'd2', which 'r' points into [weavec-safe:call-alias]}}
std::size_t c17() { auto f = [&r = d2.rows[0]] { wipe2(); return r.name.size(); }; return f(); } // expected-error {{the lambda may change the global 'd2', which 'f' points into [weavec-safe:call-alias]}} // expected-error {{'r' points into the global 'd2', which the call to 'wipe2' may change [weavec-safe:stale-borrow]}}
std::size_t c18() { std::function<std::size_t()> f = [&r = d2.rows[0]] { wipe2(); return r.name.size(); }; return f(); } // expected-error {{'function' may change the global 'd2', which '[&r = d2.rows[0]] { wipe2(); return r...' points into [weavec-safe:call-alias]}} // expected-error {{the lambda may change the global 'd2', which 'f' points into [weavec-safe:call-alias]}} // expected-error {{'r' points into the global 'd2', which the call to 'wipe2' may change [weavec-safe:stale-borrow]}}
std::size_t c19() { const Ref r{d2.rows[0]}; wipe2(); return r.row.name.size(); } // expected-error {{'r' points into the global 'd2', which the call to 'wipe2' may change [weavec-safe:stale-borrow]}}
struct View { std::vector<const Row *> picked; }; 
std::size_t c20() { View v; for (const Row &r : d2.rows) v.picked.push_back(&r); touch(); return v.picked.size(); }
// member functions
struct Store { std::vector<Row> rows; static Store &get() { thread_local Store s; return s; }
  std::size_t b1(const Row &r) { rows.clear(); return r.name.size(); }
  std::size_t b2() { std::size_t n = 0; for (const Row &r : rows) { get().rows.clear(); n += r.name.size(); } return n; }
  std::size_t b3() const { return rows.size(); }
  void b4(const std::string &n) { get().rows.push_back({n, {}}); } };
std::size_t e1() { return Store::get().b1(Store::get().rows[0]); } // expected-error {{'Store::get().rows[0]' points into the global 's', which 'b1' may change through 'Store::get()' [weavec-safe:call-alias]}}
std::size_t e2() { return Store::get().b2(); }
void e4() { Store::get().b4(Store::get().rows[0].name); } // expected-error {{'b4' may change the global 's', which 'Store::get().rows[0].name' points into [weavec-safe:call-alias]}}
} // namespace given
namespace everyday {
// what programs with thread_local state do every day
enum class Level { Debug, Info };
class Logger { public: static Logger &local() { thread_local Logger l; return l; }
  void add(Level l, std::string_view text) { if (l < min_) return; lines_.emplace_back(text); if (lines_.size() > 100) flush(); }
  void flush() { for (const std::string &line : lines_) total_ += line.size(); lines_.clear(); }
  std::size_t total() const { return total_; } const std::vector<std::string> &lines() const { return lines_; }
private: Level min_ = Level::Info; std::vector<std::string> lines_; std::size_t total_ = 0; };
void info(std::string_view text) { Logger::local().add(Level::Info, text); }
class Svc { public: void run(const std::vector<std::string> &jobs) { for (const std::string &job : jobs) { info(job); done_.push_back(job); info("done " + job); } } const std::vector<std::string> &done() const { return done_; } private: std::vector<std::string> done_; };
std::size_t serve() { Svc s; s.run({"a", "b"}); for (const std::string &d : s.done()) info(d); return Logger::local().total(); }
std::size_t all() { std::size_t n = 0; for (const std::string &l : Logger::local().lines()) n += l.size(); return n; }
void echo() { for (const std::string &l : Logger::local().lines()) info(l); } // expected-error {{'info' may change the global 'l', which 'l' points into [weavec-safe:call-alias]}}
// an arena of nodes with a free list
struct Node { int v = 0; std::unique_ptr<Node> next; };
static thread_local std::unique_ptr<Node> pool;
std::unique_ptr<Node> take(int v) { if (!pool) return std::make_unique<Node>(Node{v, nullptr}); std::unique_ptr<Node> n = std::move(pool); pool = std::move(n->next); n->v = v; return n; }
void give(std::unique_ptr<Node> n) { n->next = std::move(pool); pool = std::move(n); }
int turn() { auto a = take(1); auto b = take(2); const int sum = a->v + b->v; give(std::move(a)); give(std::move(b)); return sum; }
// a memo
static thread_local std::map<std::pair<int, int>, long> memo;
long paths(int r, int c) { if (r == 0 || c == 0) return 1; if (auto it = memo.find({r, c}); it != memo.end()) return it->second; const long n = paths(r - 1, c) + paths(r, c - 1); memo[{r, c}] = n; return n; }
long paths2(int r, int c) { if (r == 0 || c == 0) return 1; long &slot = memo[{r, c}]; if (slot == 0) slot = paths2(r - 1, c) + paths2(r, c - 1); return slot; }
// an error message, errno like
static thread_local std::string last_error;
bool fail(std::string text) { last_error = std::move(text); return false; }
std::string take_error() { return std::exchange(last_error, {}); }
bool parse(std::string_view s, int &out) { if (s.empty()) return fail("empty"); out = static_cast<int>(s.size()); return true; }
std::string report() { int n = 0; if (!parse("", n)) return "error: " + last_error; return std::to_string(n); }
bool again() { if (!parse(last_error, *std::make_unique<int>())) return false; return fail(last_error + "!"); } // expected-error {{'parse' may change the global 'last_error', which 'last_error' points into [weavec-safe:call-alias]}}
// a random source
struct Rng { unsigned s = 1; unsigned next() { s = s * 1103515245 + 12345; return s; } };
Rng &rng() { thread_local Rng r; return r; }
std::vector<int> shuffled(std::vector<int> v) { for (std::size_t i = v.size(); i > 1; --i) std::swap(v[i - 1], v[rng().next() % i]); return v; }
// a transaction guard with a local copy
struct Settings { std::string theme = "dark"; int size = 12; std::map<std::string, std::string> more; };
static thread_local Settings settings;
class Override { public: explicit Override(Settings s) : saved_(std::exchange(settings, std::move(s))) {} ~Override() { settings = std::move(saved_); } Override(const Override &) = delete; Override &operator=(const Override &) = delete; private: Settings saved_; };
int with(int size) { Settings s = settings; s.size = size; Override o(std::move(s)); return settings.size; }
const std::string *find(const std::string &k) { auto it = settings.more.find(k); return it == settings.more.end() ? nullptr : &it->second; } // one // expected-error {{what is returned points into the global 'settings', which a call of the program may change [weavec-safe:escape]}}
std::optional<std::string> find2(const std::string &k) { auto it = settings.more.find(k); if (it == settings.more.end()) return std::nullopt; return it->second; }
void use(const Settings &s) { info(s.theme); } void use2() { use(settings); }
void set(const std::string &k, std::string v) { settings.more[k] = std::move(v); info(settings.more[k]); info(k); }
void copyAll() { for (const auto &[k, v] : settings.more) info(k + v); }
void upd() { for (auto &[k, v] : settings.more) { info(k); v += "!"; } }
} // namespace everyday
namespace views {
struct Row { std::string name; };
static thread_local std::vector<Row> rows;
void wipe() { rows.clear(); }
struct Ref { const Row &row; std::size_t size() const { wipe(); return row.name.size(); } };
struct Hold { Ref r; std::size_t size() const { return r.size(); } };
std::size_t a1() { const Ref r{rows[0]}; return r.size(); } // expected-error {{'size' may change the global 'rows', which 'r' points into [weavec-safe:call-alias]}}
std::size_t a2() { const std::optional<Ref> r = Ref{rows[0]}; return r->size(); } // expected-error {{'size' may change the global 'rows', which 'r' points into [weavec-safe:call-alias]}}
std::size_t a3() { const std::optional<Ref> r = Ref{rows[0]}; return (*r).size(); } // expected-error {{'size' may change the global 'rows', which '*r' points into [weavec-safe:call-alias]}}
std::size_t a4() { const std::optional<Ref> r = Ref{rows[0]}; return r.value().size(); } // expected-error {{'size' may change the global 'rows', which 'r.value()' points into [weavec-safe:call-alias]}}
std::size_t a5() { const auto r = std::make_unique<Ref>(Ref{rows[0]}); return r->size(); } // expected-error {{'size' may change the global 'rows', which 'r' points into [weavec-safe:call-alias]}}
std::size_t a6() { const std::pair<Ref, int> r{Ref{rows[0]}, 1}; return r.first.size(); } // expected-error {{'size' may change the global 'rows', which 'r.first' points into [weavec-safe:call-alias]}}
std::size_t a7() { const Hold h{{rows[0]}}; return h.size(); } // expected-error {{'size' may change the global 'rows', which 'h' points into [weavec-safe:call-alias]}}
std::size_t a8() { const Hold h{{rows[0]}}; return h.r.size(); } // expected-error {{'size' may change the global 'rows', which 'h.r' points into [weavec-safe:call-alias]}}
std::size_t a9() { const std::vector<Ref> v{Ref{rows[0]}}; return v[0].size(); } // expected-error {{'size' may change the global 'rows', which 'v[0]' points into [weavec-safe:call-alias]}}
std::size_t a10() { const std::vector<Ref> v{Ref{rows[0]}}; std::size_t n = 0; for (const Ref &r : v) n += r.size(); return n; } // expected-error {{'size' may change the global 'rows', which 'r' points into [weavec-safe:call-alias]}}
std::size_t a11() { const Ref r{rows[0]}; const Ref *p = &r; return p->size(); } // expected-error {{'size' may change the global 'rows', which 'p' points into [weavec-safe:call-alias]}}
std::size_t size(const Ref &r) { wipe(); return r.row.name.size(); }
std::size_t b1() { const Ref r{rows[0]}; return size(r); } // expected-error {{'size' may change the global 'rows', which 'r' points into [weavec-safe:call-alias]}}
std::size_t b2() { const std::optional<Ref> r = Ref{rows[0]}; return size(*r); } // expected-error {{'size' may change the global 'rows', which '*r' points into [weavec-safe:call-alias]}}
std::size_t b3() { const std::vector<Ref> v{Ref{rows[0]}}; return size(v[0]); } // expected-error {{'size' may change the global 'rows', which 'v[0]' points into [weavec-safe:call-alias]}}
} // namespace views
