// RFC 0046 §2 (D4): what an owning pointer reached through a `const` path
// holds is used as `const` (`owner-path`); a raw pointer member is not one.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <memory>
#include <string>
#include <utility>
#include <vector>

struct Impl {
  int count = 0;
  std::string name;
};
void touch(Impl &impl);
void see(const Impl &impl);

class Widget {
  std::unique_ptr<Impl> impl_ = std::make_unique<Impl>();
  int *raw_ = nullptr;

public:
  int count() const { return impl_->count; }
  void bump() const { impl_->count++; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  void rename() const { impl_->name = "x"; } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  const std::string &name() const { return impl_->name; }
  void bumpRaw() const { ++*raw_; }
  void reset() { impl_->count = 0; }
  void pass() const { touch(*impl_); } // expected-error {{'this->impl_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  void look() const { see(*impl_); }
};
int throughConstLocal(const std::unique_ptr<Impl> &p) {
  p->count = 1; // expected-error {{'p' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  return p->count;
}
// What the library stores as a pointer to `const` is only read (RFC 0046,
// amendment 44).
struct Keeper {
  Keeper(Impl *kept, int);
};
int stored(const std::vector<std::unique_ptr<Impl>> &all) {
  std::vector<std::pair<const Impl *, int>> read;
  std::vector<std::pair<Impl *, int>> written;
  std::vector<Keeper> keepers;
  for (const auto &each : all) {
    read.emplace_back(each.get(), 1);
    written.emplace_back(each.get(), 1); // expected-error {{'each' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
    keepers.emplace_back(each.get(), 1); // expected-error {{'each' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  }
  return read.empty() ? 0 : read.back().first->count;
}
