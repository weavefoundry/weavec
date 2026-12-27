// RFC 0053, amendment 137: two members of a member lie apart, as two members of
// one object do: a change of the one ends no borrow into the other.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <map>
#include <string>
#include <utility>
#include <vector>
struct Graph {
  std::vector<int> nodes;
  void add(int id) { nodes.push_back(id); }
};
struct State {
  std::map<int, int> jobs;
  Graph graph;
  std::vector<int> order;
  void push(int id) { order.push_back(id); }
  void clear() { jobs.clear(); }
};
struct Outer {
  State state;
  std::pair<std::vector<int>, std::vector<int>> halves;
};
class Scheduler {
public:
  void apart() {
    for (const auto &[id, job] : state_.jobs)
      state_.graph.add(id);
  }
  void throughBodies() {
    for (const auto &[id, job] : state_.jobs)
      state_.push(id);
  }
  void same() {
    for (const auto &[id, job] : state_.jobs) // expected-error {{the loop over 'this->state_.jobs' continues after 'erase' may have changed 'state_' [weavec-safe:stale-borrow]}}
      state_.jobs.erase(id);
  }
  void whole() {
    for (const auto &[id, job] : state_.jobs) // expected-error {{the loop over 'this->state_.jobs' continues after 'operator=' may have changed 'state_' [weavec-safe:stale-borrow]}}
      state_ = State{};
  }
  void byBody() {
    for (const auto &[id, job] : state_.jobs) // expected-error {{the loop over 'this->state_.jobs' continues after 'clear' may have changed 'state_' [weavec-safe:stale-borrow]}}
      state_.clear();
  }
  int moved() {
    const int &first = state_.order.front();
    State taken = std::move(state_);
    state_ = State{};
    return first; // expected-error {{'first' points into 'state_', which was moved [weavec-safe:stale-borrow]}}
  }

private:
  State state_;
};
int locals(Outer &outer) {
  Outer own;
  for (const int each : own.state.order)
    own.state.graph.add(each);
  const int &first = outer.state.order.front();
  outer.state.graph.nodes.clear();
  outer.halves.first.clear();
  return first;
}
int halves(Outer &outer) {
  const int &first = outer.halves.first.front();
  outer.halves.second.clear();
  const int kept = first;
  outer.halves.first.clear();
  return kept + first; // expected-error {{'first' points into 'outer.halves', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int swapped(Outer &outer, State &other) {
  const int &first = outer.state.order.front();
  std::swap(outer.state, other);
  return first; // expected-error {{'first' was taken from 'outer.state' before the call to 'swap', which may change what 'outer.state' owns [weavec-safe:stale-borrow]}}
}
int lambda(Outer &outer) {
  const int &first = outer.state.order.front();
  const auto change = [&] { outer.state.graph.add(1); };
  change();
  const auto end = [&] { outer.state.order.clear(); };
  end();
  return first; // expected-error {{'first' was taken from 'outer.state' before the call of 'change', which changes 'outer.state' [weavec-safe:stale-borrow]}}
}
