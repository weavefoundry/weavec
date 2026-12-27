// RFC 0046, amendment 51: the note of a type that is not safe to share names the
// member that is the cause, and why, however deep it lies; and a value beside a
// lock is not advised to be a `weavec::cell`, which is for one thread.
// RUN: not %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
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
