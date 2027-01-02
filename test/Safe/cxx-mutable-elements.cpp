// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0053, amendment 102: a const member function of the library that calls
// nothing of the elements (a container's begin(), an object's
// shared_from_this()) changes none of what is mutable in them. One that compares
// elements may.

#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>
struct Task { std::vector<int> dependents; };
void submit(std::shared_ptr<const class Run> run, int task);
void use(const auto &...);
class Run : public std::enable_shared_from_this<Run> {
public:
  explicit Run(std::vector<Task> tasks) : tasks_(std::move(tasks)) {}
  void start(int task) const;
  void note(int i) const;
  void own() const;
  void drop() const;
  const std::vector<int> &waiting() const { return waiting_; }
private:
  const std::vector<Task> tasks_;
  mutable std::vector<int> waiting_;
};
void Run::start(int task) const { for (const int next : tasks_[task].dependents) submit(shared_from_this(), next); }
void Run::own() const { for (int each : waiting_) { note(each); submit(shared_from_this(), each); } } // expected-error {{the loop over 'this->waiting_' continues after 'note' may have changed 'this object' [weavec-safe:stale-borrow]}}
void Run::drop() const { for (int each : waiting_) submit(weak_from_this().lock(), each); }
// A container's own functions run nothing of its elements.
struct Holder {
  std::vector<std::shared_ptr<Run>> shared; std::vector<Run> runs; std::map<int, Run> byId;
  void loop() const;
  void size() const;
  void found() const;
  void again() const;
  void through() const;
};
void Holder::loop() const { for (const Run &r : runs) use(r); }
void Holder::size() const { const std::vector<int> &w = runs[0].waiting(); use(runs.size(), runs.front(), byId.find(3), byId.at(1)); use(w); }
void Holder::found() const { const std::vector<int> &w = runs[0].waiting(); for (int x : w) { runs[0].note(1); use(x); } } // expected-error {{the loop over 'w' continues after 'note' may have changed 'runs' [weavec-safe:stale-borrow]}}
void Holder::again() const { const std::vector<int> &w = byId.at(2).waiting(); for (int x : w) { byId.at(2).note(1); use(x); } } // expected-error {{the loop over 'w' continues after 'note' may have changed 'byId' [weavec-safe:stale-borrow]}}
void Holder::through() const { const std::vector<int> &w = shared[0]->waiting(); for (int x : w) { shared[0]->note(1); use(x); } } // expected-error {{'this->shared[0]' is reached through a 'std::shared_ptr', and 'note' may change what it owns [weavec-safe:owner-path]}} expected-error {{the loop over 'w' continues after 'note' may have changed 'shared' [weavec-safe:stale-borrow]}}
// One that compares elements runs their operators, which may change them.
struct Counting {
  mutable std::vector<int> asked;
  int id = 0;
  bool operator<(const Counting &other) const;
  bool operator==(const Counting &other) const;
};
struct Set { std::set<Counting> all; std::vector<Counting> list; bool f(const Counting &c) const; bool g(const Set &c) const; };
bool Set::f(const Counting &c) const { const std::vector<int> &w = all.begin()->asked; const bool has = all.contains(c); use(w); return has; } // expected-error {{'w' points into 'all', which 'contains' may have changed [weavec-safe:stale-borrow]}}
bool Set::g(const Set &c) const { const std::vector<int> &w = list.front().asked; const bool has = list == c.list; use(w); return has; } // expected-error {{'w' was taken from 'list' before the call to 'operator==', which may change what 'list' owns [weavec-safe:stale-borrow]}}
