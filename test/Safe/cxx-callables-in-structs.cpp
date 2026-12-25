// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 81: a struct with a std::function in it, made where it
// is stored, or copied out of a local that holds one, holds what the lambda
// captured.
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct Command {
  std::string name;
  std::function<void()> run;
};
struct Made {
  Made(std::string n, std::function<void()> r)
      : name(std::move(n)), run(std::move(r)) {}
  std::string name;
  std::function<void()> run;
};

struct Shell {
  std::vector<Command> commands;
  std::vector<Made> made;
  std::map<int, Command> table;
  std::optional<Command> last;
  std::unique_ptr<Command> only;
  std::shared_ptr<Made> shared;
  Command one;

  void emplaced() {
    int n = 0;
    commands.emplace_back("b", [&n] { ++n; }); // expected-error {{a borrow of 'n' is stored in 'this->commands', which outlives it [weavec-safe:escape]}}
    made.emplace_back("b", [&n] { ++n; }); // expected-error {{a borrow of 'n' is stored in 'this->made', which outlives it [weavec-safe:escape]}}
    table.try_emplace(1, "b", [&n] { ++n; }); // expected-error {{a borrow of 'n' is stored in 'this->table', which outlives it [weavec-safe:escape]}}
    last.emplace("b", [&n] { ++n; }); // expected-error {{a borrow of 'n' is stored in 'this->last', which outlives it [weavec-safe:escape]}}
  }
  void allocated() {
    int n = 0;
    only = std::make_unique<Command>("b", [&n] { ++n; }); // expected-error {{a borrow of 'n' is stored in 'this->only', which outlives it [weavec-safe:escape]}}
    shared = std::make_shared<Made>("b", [&n] { ++n; }); // expected-error {{a borrow of 'n' is stored in 'this->shared', which outlives it [weavec-safe:escape]}}
    auto local = std::make_unique<Command>("b", [&n] { ++n; });
    only = std::move(local); // expected-error {{a borrow of 'n' is stored in 'this->only', which outlives it [weavec-safe:escape]}}
  }
  void copied() {
    int n = 0;
    Made local("b", [&n] { ++n; });
    made.push_back(local); // expected-error {{a borrow of 'n' is stored in 'this->made', which outlives it [weavec-safe:escape]}}
    std::vector<Made> several;
    several.emplace_back("c", [&n] { ++n; });
    made.insert(made.end(), several.begin(), several.end()); // expected-error {{a borrow of 'n' is stored in 'this->made', which outlives it [weavec-safe:escape]}}
    for (const Made &each : several)
      made.push_back(each); // expected-error {{a borrow of 'n' is stored in 'this->made', which outlives it [weavec-safe:escape]}}
    made = several; // expected-error {{a borrow of 'n' is stored in 'this->made', which outlives it [weavec-safe:escape]}}
  }
  void captured(const std::function<void()> &lent) {
    commands.emplace_back("b", lent); // expected-error {{'this->commands' would keep 'lent', which may hold borrows of its caller's locals [weavec-safe:escape]}}
    commands.emplace_back("c", [this] { made.clear(); }); // expected-error {{a callable that captures 'this' is stored in 'this->commands' [weavec-safe:escape]}}
  }
  // Who gives one that holds a borrow is asked.
  void add(const Made &each) { made.push_back(each); }
  void addAll(const std::vector<Made> &all) {
    made.insert(made.end(), all.begin(), all.end());
  }
  // What owns what it uses may be kept.
  void owned(const std::string &name, Made given) {
    commands.emplace_back(name, [name] { (void)name.size(); });
    commands.push_back({name, [name] { (void)name.size(); }});
    made.push_back(std::move(given));
    made.push_back(made[0]);
    one = commands[0];
    std::swap(commands[0], commands[1]);
  }
};

void run(const Made &each) { each.run(); }
void runAll(const std::vector<Made> &all) {
  for (const Made &each : all) {
    each.run();
    run(each);
  }
}
void unknown(const Made &each);

void lent(Shell &shell) {
  std::string log;
  Made local("b", [&log] { log += "b"; });
  run(local);
  std::vector<Made> all;
  all.push_back(local);
  all.emplace_back("c", [&log] { log += "c"; });
  for (Made &each : all)
    each.run();
  runAll(all);
  log.clear();
  all[0].run();
  shell.add(local); // expected-error {{'local' holds a callable that uses 'log', and 'add' may keep a copy of it [weavec-safe:escape]}}
  shell.addAll(all); // expected-error {{'all' holds a callable that uses 'log', and 'addAll' may keep a copy of it [weavec-safe:escape]}}
  unknown(local); // expected-error {{'local' holds a callable that uses 'log', and 'unknown' may keep a copy of it [weavec-safe:escape]}}
}

std::vector<Made> returned() {
  int n = 0;
  std::vector<Made> all;
  all.emplace_back("b", [&n] { ++n; });
  return all; // expected-error {{'all' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
}
Made element() {
  int n = 0;
  std::vector<Made> all;
  all.emplace_back("b", [&n] { ++n; });
  Made first = all[0];
  return first; // expected-error {{'first' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
}
void ended() {
  std::vector<Command> all;
  {
    int n = 0;
    all.emplace_back("b", [&n] { ++n; });
  }
  all[0].run(); // expected-error {{'all' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
