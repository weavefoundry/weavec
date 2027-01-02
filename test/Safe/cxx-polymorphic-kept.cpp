// An object behind a base that borrows a local does not outlive it in a
// container, a member or an element; a reference to one ends with its owner;
// and what crosses into a thread behind a base is each class derived from it
// (RFC 0053, amendment 36; RFC 0046, amendment 27).
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

struct Job { virtual ~Job() = default; virtual void run() = 0; };
struct Lends : Job { int &n; explicit Lends(int &n) : n(n) {} void run() override { ++n; } };
struct Owns : Job { int n; explicit Owns(int n) : n(n) {} void run() override { ++n; } };
using Any = std::unique_ptr<Job>;

void owned(std::vector<Any> &v, std::vector<int> &w) { for (int x : w) v.push_back(std::make_unique<Owns>(x)); }
void local() { int n = 0; std::vector<Any> v; v.push_back(std::make_unique<Lends>(n)); v[0]->run(); }
void after() { std::vector<Any> v; int n = 0; v.push_back(std::make_unique<Lends>(n)); v[0]->run(); } // expected-error {{'n' is destroyed before 'v', whose destructor may use it [weavec-safe:stale-borrow]}}
void pushed(std::vector<Any> &v) { int n = 0; v.push_back(std::make_unique<Lends>(n)); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void moved(std::vector<Any> &v) { int n = 0; Any p = std::make_unique<Lends>(n); v.push_back(std::move(p)); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void out(Any &p) { int n = 0; p = std::make_unique<Lends>(n); } // expected-error {{a borrow of 'n' is stored in 'p', which outlives it [weavec-safe:escape]}}
void element(std::map<int, Any> &m) { int n = 0; m[1] = std::make_unique<Lends>(n); } // expected-error {{a borrow of 'n' is stored in 'm[1]', which outlives it [weavec-safe:escape]}}
void shared(std::vector<std::shared_ptr<Job>> &v) { int n = 0; v.push_back(std::make_shared<Lends>(n)); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
class Jobs {
  Any one_;
  std::vector<Any> all_;
public:
  void member() { int n = 0; one_ = std::make_unique<Lends>(n); } // expected-error {{a borrow of 'n' is stored in 'this->one_', which outlives it [weavec-safe:escape]}}
  void lent(int &n) { all_.push_back(std::make_unique<Lends>(n)); } // expected-error {{'this->all_' would keep a borrow of the parameter 'n', which is lent for the call only [weavec-safe:escape]}}
  void given(Any p) { all_.push_back(std::move(p)); one_ = std::move(all_[0]); }
};

// What owns the object ends the references to it.
void reads(std::vector<Any> &v) { for (auto &p : v) p->run(); Job &b = *v[0]; b.run(); v.clear(); }
void reset(Any p) { Job &b = *p; p.reset(); b.run(); } // expected-error {{'b' points into 'p', which 'reset' may have changed [weavec-safe:stale-borrow]}}
void cleared(std::vector<Any> &v) { Job &b = *v[0]; v.clear(); b.run(); } // expected-error {{'b' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void pointer(std::map<int, Any> &m) { Job *b = m[0].get(); m.erase(0); b->run(); } // expected-error {{'b' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}

// Threads.
struct Task { virtual ~Task() = default; virtual void run() = 0; };
struct Counts : Task { std::shared_ptr<int> n; explicit Counts(std::shared_ptr<int> n) : n(std::move(n)) {} void run() override { ++*n; } };
void crosses(std::unique_ptr<Task> t) { std::jthread j([t = std::move(t)]() mutable { t->run(); }); } // expected-error {{'t' is copied into a thread, and 'std::unique_ptr<Task>' can be changed by two threads at once [weavec-safe:thread-send]}}
class Queue { std::mutex mu_; std::vector<std::unique_ptr<Task>> tasks_; public: void add(std::unique_ptr<Task> t) { const std::lock_guard lock(mu_); tasks_.push_back(std::move(t)); } };
void queued(Queue &q) { std::jthread j([&q] { q.add(nullptr); }); } // expected-error {{'q' is shared with a thread, and a 'std::shared_ptr' that it may hold points to what others can change [weavec-safe:thread-share]}}
struct Shape { virtual ~Shape() = default; virtual int area() const = 0; };
struct Square final : Shape { int side = 1; int area() const override { return side * side; } };
struct Both final : Shape { std::vector<std::unique_ptr<Shape>> of; int area() const override { return of[0]->area(); } };
void sends(std::unique_ptr<Shape> s) { std::jthread j([s = std::move(s)] { s->area(); }); }
