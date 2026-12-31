// RFC 0049 amendment 37: a guard that can be moved, which points to what it
// gives back to until it was: the member is a borrow, `WEAVEC_BORROWED`.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.cpp
// RUN: cd %t && not env WEAVEC_CACHE_DIR=%t/cache %weavec check f.cpp -- -std=c++20 > %t/check
// RUN: FileCheck %s --input-file=%t/check --check-prefix=ERRORS
// ERRORS: the address of 'pool' is kept by 'pool_', and 'Lease' only borrows it [weavec-safe:escape]
// ERRORS: note: fix (likely): declare the member 'Pool *WEAVEC_BORROWED pool_', a view's; a 'Lease' that was moved holds none
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.cpp -- -std=c++20 | FileCheck %s --check-prefix=FIX
// FIX: errors before, 0 after
// RUN: FileCheck %s --input-file=%t/f.cpp
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %t/f.cpp -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %t/f.cpp -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// OUT: {{^}}1 out, 1 out, 0 out: 0{{$}}
#include <cstdio>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class Pool {
  std::vector<std::string> free_;
  std::function<void(int)> watch_;
  int out_ = 0;

public:
  class Lease {
  public:
    explicit Lease(Pool &pool) : pool_(&pool), text_(pool.take()) {}
    Lease(Lease &&other) noexcept
        : pool_(std::exchange(other.pool_, nullptr)),
          text_(std::move(other.text_)) {}
    Lease &operator=(Lease &&) = delete;
    ~Lease() {
      if (pool_ != nullptr)
        pool_->give(std::move(text_));
    }
    std::string &text() { return text_; }

  private:
    // CHECK: Pool *WEAVEC_BORROWED pool_;
    Pool *pool_;
    std::string text_;
  };

  void watch(std::function<void(int)> watch) { watch_ = std::move(watch); }
  Lease lease() { return Lease(*this); }
  int out() const { return out_; }

private:
  std::string take() {
    ++out_;
    if (watch_)
      watch_(out_);
    if (free_.empty())
      return {};
    std::string text = std::move(free_.back());
    free_.pop_back();
    return text;
  }
  void give(std::string text) {
    --out_;
    free_.push_back(std::move(text));
  }
};
struct Job {
  std::optional<Pool::Lease> buffer;
};
int main() {
  Pool pool;
  int seen = 0;
  pool.watch([&seen](int out) { seen = out; });
  {
    Job job;
    job.buffer.emplace(pool.lease());
    job.buffer->text() = "abc";
    std::printf("%d out, ", seen);
  }
  {
    Pool::Lease lease = pool.lease();
    lease.text() += "d";
    std::printf("%d out, ", pool.out());
  }
  std::printf("%d out: %d\n", pool.out(), 0);
}
