// RFC 0053, amendment 217: the note names the member that a captured shared
// pointer borrows by, and what to write there.
// RUN: not %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe %s 2>&1 | FileCheck %s

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>

struct Queue {
  std::vector<std::function<void()>> work;
  void post(std::function<void()> each) { work.push_back(std::move(each)); }
};

struct Named : std::enable_shared_from_this<Named> {
  explicit Named(std::vector<std::string> &names WEAVEC_LIFETIMEBOUND)
      : names(names) {}
  void later(Queue &queue) {
    // CHECK: [[#@LINE+4]]:{{[0-9]+}}: error: the lambda is kept by what 'post' keeps and captures 'self', which holds a borrow [weavec-safe:escape]
    // CHECK: note: 'names' of 'Named' is a reference, and the callable could
    // CHECK-SAME: outlive what it names; give the callable the
    // CHECK-SAME: as an argument where it is called
    queue.post([self = shared_from_this()] { self->say(); });
  }
  void say() const {}
  std::vector<std::string> &names;
};

struct Titled : std::enable_shared_from_this<Titled> {
  explicit Titled(std::string_view title WEAVEC_LIFETIMEBOUND) : title(title) {}
  void later(Queue &queue) {
    // CHECK: [[#@LINE+3]]:{{[0-9]+}}: error: the lambda is kept by what 'post' keeps and captures 'self', which holds a borrow [weavec-safe:escape]
    // CHECK: note: 'title' of 'Titled' is a view, and the callable could outlive
    // CHECK-SAME: what it points into; keep a copy that owns its data
    queue.post([self = shared_from_this()] { self->say(); });
  }
  void say() const {}
  std::string_view title;
};

struct Log {
  void line(std::string text) {
    std::lock_guard lock(mutex);
    lines.push_back(std::move(text));
  }

private:
  std::mutex mutex;
  std::vector<std::string> lines;
};

struct Logging : std::enable_shared_from_this<Logging> {
  explicit Logging(Log &log WEAVEC_LIFETIMEBOUND) : log(log) {}
  void later(Queue &queue) {
    // CHECK: [[#@LINE+3]]:{{[0-9]+}}: error: the lambda is kept by what 'post' keeps and captures 'self', which holds a borrow [weavec-safe:escape]
    // CHECK: note: 'log' of 'Logging' is a reference, and the callable could
    // CHECK-SAME: outlive what it names; keep a 'Log *const log', or a 'std::shared_ptr'
    queue.post([self = shared_from_this()] { self->say(); });
  }
  void say() const { log.line("x"); }
  Log &log;
};
