// RFC 0053 amendment 83: callables that captured the object they are kept in,
// in a local, a heap block and a member of another object, in each build.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-checks=verify %s -o %t && %t 2>&1 | FileCheck %s
#include <cstdio>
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
class Game {
public:
  explicit Game(int turn) : turn_(turn), start_([this] { ++turn_; }) {
    commands_.push_back({"add", [this] { items_.push_back(turn_); }});
    table_["drop"] = [this] {
      items_.clear();
      ++turn_;
    };
    say_ = [this, text = std::string("a name longer than its small buffer")] {
      std::printf("%d %zu %zu\n", turn_, items_.size(), text.size());
    };
  }
  Game(const Game &) = delete;
  Game &operator=(const Game &) = delete;
  void play() {
    start_();
    for (const Command &command : commands_)
      command.run();
    say_();
    table_.at("drop")();
    const auto say = say_;
    say();
  }

private:
  int turn_;
  std::vector<int> items_;
  std::vector<Command> commands_;
  std::map<std::string, std::function<void()>> table_;
  std::function<void()> say_;
  std::function<void()> start_;
};
struct Two {
  Game a{10}, b{20};
};

int main() {
  // CHECK: {{^}}1 1 35{{$}}
  // CHECK-NEXT: {{^}}2 0 35{{$}}
  // CHECK-NEXT: {{^}}2 1 35{{$}}
  // CHECK-NEXT: {{^}}3 0 35{{$}}
  for (int i = 0; i < 2; ++i) {
    Game game(i);
    game.play();
  }
  // CHECK-NEXT: {{^}}8 1 35{{$}}
  // CHECK-NEXT: {{^}}9 0 35{{$}}
  auto block = std::make_unique<Game>(7);
  block->play();
  // CHECK-NEXT: {{^}}6 1 35{{$}}
  // CHECK-NEXT: {{^}}7 0 35{{$}}
  std::optional<Game> maybe;
  maybe.emplace(5);
  maybe->play();
  // CHECK-NEXT: {{^}}11 1 35{{$}}
  // CHECK-NEXT: {{^}}12 0 35{{$}}
  // CHECK-NEXT: {{^}}21 1 35{{$}}
  // CHECK-NEXT: {{^}}22 0 35{{$}}
  // CHECK-NOT: {{.}}
  Two two;
  two.a.play();
  two.b.play();
}
