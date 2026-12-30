// RFC 0049 amendment 32: a class whose objects the file makes as locals, or in
// a function that returns them, is one of views: the pointer that such a
// handle keeps is WEAVEC_BORROWED. One that something stores is not.
// RUN: not %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -fdiagnostics-parseable-fixits %s 2>&1 | FileCheck %s
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>

class Config;
class Subscription {
public:
  Subscription(Config *config, int id) : config_(config), id_(id) {}
  Subscription(Subscription &&other) noexcept
      : config_(std::exchange(other.config_, nullptr)), id_(other.id_) {}
  Subscription &operator=(Subscription &&) = delete;
  ~Subscription();

private:
  Config *config_;
  int id_;
};
class Config {
public:
  [[nodiscard]] Subscription watch(std::function<void(int)> listener) {
    listeners_[++next_] = std::move(listener);
    return Subscription(this, next_);
  }
  void forget(int id) { listeners_.erase(id); }

private:
  std::map<int, std::function<void(int)>> listeners_;
  int next_ = 0;
};
Subscription::~Subscription() {
  if (config_ != nullptr)
    config_->forget(id_);
}
int use(Config &config) {
  int seen = 0;
  Subscription one = config.watch([&seen](int value) { seen += value; });
  return seen;
}
// CHECK: error: the address of 'config' is kept by 'config_', and 'Subscription' only borrows it [weavec-safe:escape]
// CHECK: note: fix (likely): declare the member 'Config *WEAVEC_BORROWED config_', a view's
// CHECK: fix-it:"{{.*}}fix-returned-handles.cpp":{{[{][0-9]+}}:11-{{[0-9]+}}:11}:"WEAVEC_BORROWED "

struct Log {
  std::string text;
};
class Entry {
public:
  explicit Entry(Log *log) : log_(log) {}
  ~Entry() { log_->text += '.'; }
  void add(char c) { log_->text += c; }

private:
  Log *log_;
};
Entry entryOf(Log &WEAVEC_ESCAPES log) { return Entry(&log); }
struct Entries {
  std::vector<Entry> all;
  void open(Log &WEAVEC_ESCAPES log) { all.push_back(entryOf(log)); }
};
// CHECK: error: the address of 'log' is kept by 'log_', and 'Entry' only borrows it [weavec-safe:escape]
// CHECK: note: fix ({{.*}}): declare it 'Log *WEAVEC_ESCAPES log'
