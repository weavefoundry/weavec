// RFC 0046, amendment 51: the note of a type that is not safe to share names the
// member that is the cause, and why, however deep it lies; and a value beside a
// lock is not advised to be a `weavec::cell`, which is for one thread.
// RUN: not %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <weavec.h>
class Command {
public:
  explicit Command(std::function<void()> WEAVEC_SENDS f) : f_(std::move(f)) {}
  void run() const { f_(); }

private:
  const std::function<void()> f_;
};
void both(const std::shared_ptr<const Command> &command) {
  std::jthread a([command] { command->run(); });
}
// CHECK: error: 'command' is copied into a thread, and 'Command' can be changed by two threads at once [weavec-safe:thread-send]
// CHECK-NOT: make 'f_' 'const'
// CHECK: note: two threads may call 'f_' of 'Command' at once, which may change what it captured, 'const' or not; call it under a 'std::mutex'

class Handler {
public:
  virtual ~Handler() = default;
  virtual void run() const = 0;
};
class Lambda : public Handler {
public:
  void run() const override { f_(); }

private:
  std::function<void()> f_;
};
class Registry {
public:
  std::shared_ptr<const Handler> find(int id) const {
    const std::lock_guard lock(mutex_);
    const auto it = handlers_.find(id);
    return it == handlers_.end() ? nullptr : it->second;
  }

private:
  mutable std::mutex mutex_;
  std::map<int, std::shared_ptr<const Handler>> handlers_;
};
void start(const std::shared_ptr<Registry> &registry) {
  std::jthread thread([registry] { (void)registry->find(1); });
}
// CHECK: error: 'registry' is copied into a thread, and 'Registry' can be changed by two threads at once [weavec-safe:thread-send]
// CHECK: note: 'handlers_' leads to 'Handler', from which 'Lambda' is derived, and two threads may call 'f_' of 'Lambda' at once

void onLine(std::function<void(const std::string &)> f);
void count() {
  auto seen = std::make_shared<std::map<std::string, int>>();
  auto mutex = std::make_shared<std::mutex>();
  onLine([seen, mutex](const std::string &line) {
    const std::lock_guard lock(*mutex);
    ++(*seen)[line];
  });
}
// CHECK: error: '*seen' is reached through a 'std::shared_ptr'
// CHECK-NOT: weavec::cell
// CHECK: note: put 'std::map<std::string, int>' and the 'std::mutex' in one class, whose member functions take the lock

// Amendment 52: a member that holds callables, and what a lambda captured that
// a pool's template puts in a task.
class Hooks {
public:
  explicit Hooks(std::vector<std::function<int(int)>> all) : all_(std::move(all)) {}
  int run(int x) const { return all_.empty() ? x : all_[0](x); }
private:
  const std::vector<std::function<int(int)>> all_;
};
void share(std::shared_ptr<const Hooks> hooks) {
  std::jthread a([hooks] { hooks->run(1); });
}
// CHECK: error: 'hooks' is copied into a thread, and 'Hooks' can be changed by two threads at once
// CHECK: note: two threads may call a callable in 'all_' of 'Hooks' at once, which may change what it captured, 'const' or not; call it under a 'std::mutex' that is a member of 'Hooks', or give each thread callables of its own

class Pool {
public:
  template <typename F> void submit(F function) {
    std::packaged_task<int()> task(std::move(function));
    const std::lock_guard lock(mutex_);
    tasks_.emplace_back([task = std::move(task)]() mutable { task(); });
  }
private:
  std::mutex mutex_;
  std::deque<std::packaged_task<void()>> tasks_;
};
void length(Pool &pool, std::string_view text) {
  pool.submit([text] { return static_cast<int>(text.size()); });
}
// CHECK: error: 'task' is a 'std::packaged_task<int ()>', which does not say what it captured, and is handed to a thread
// CHECK: note: the lambda that is given for it captures 'text', a 'std::string_view': capture a copy that owns its data

// A parameter: what two threads could change in it is named too.
struct Tagged {
  std::vector<std::string> names;
};
struct Parameter {
  Tagged tagged;
  void add() { tagged.names.push_back("x"); }
};
// CHECK: error: 'parameter' is shared with a thread, and 'Parameter' is not safe to share
// CHECK-NEXT: return
// CHECK: note: two threads could change 'tagged' of 'Parameter' at once, and a parameter is lent only to a thread that a local of this function holds
std::jthread lendsParameter(Parameter &parameter) {
  return std::jthread([&parameter] { parameter.add(); });
}
