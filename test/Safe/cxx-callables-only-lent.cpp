// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 157: a `std::function` given by reference to `const` is
// lent for the call, whatever the object of the call could keep: a definition
// that keeps it is the error.
#include <weavec.h>
#include <functional>
#include <memory>

class StateMachine {
 public:
  virtual ~StateMachine() = default;
  virtual int query() const = 0;
};
class Cluster {
 public:
  bool run_until(const std::function<bool(const Cluster&)>& condition);  // in another file

 private:
  std::unique_ptr<StateMachine> machine_;
};

bool wait(Cluster& cluster, int ticket) {
  return cluster.run_until([&](const Cluster&) { return ticket > 3; });
}
#include <functional>
#include <vector>

class Loop {
 public:
  using Handler = std::function<void(int)>;
  void run(const Handler& handler);

 private:
  void turn(const Handler& handler);
  std::vector<std::function<void()>> timers_;
};

void Loop::turn(const Handler& handler) { handler(1); }
void Loop::run(const Handler& handler) {
  for (int i = 0; i < 3; ++i) turn(handler);
}
class Keeper {
public:
  void on(const std::function<void(int)> &observer);
  void keep(const std::function<void(int)> &WEAVEC_ESCAPES observer);
  void run() const;

private:
  std::function<void(int)> observer_;
};
void kept() {
  Keeper keeper;
  {
    int seen = 0;
    keeper.on([&seen](int id) { seen = id; });
  }
  keeper.run();
}
void Keeper::on(const std::function<void(int)> &observer) { observer_ = observer; } // expected-error {{'this->observer_' would keep 'observer', which may hold borrows of its caller's locals [weavec-safe:escape]}}
void kept2() {
  Keeper keeper;
  {
    int seen = 0;
    keeper.keep([&seen](int id) { seen = id; }); // expected-error {{a temporary is kept by 'keep' [weavec-safe:escape]}}
  }
  keeper.run(); // expected-error {{'keeper' points into 'seen', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
