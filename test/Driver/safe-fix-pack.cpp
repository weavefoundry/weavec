// RFC 0049 amendment 36: what a template keeps of the arguments that it passes
// on is written on its pack, and RFC 0053 amendment 257: a number that a
// constructor takes by value is no temporary that is kept.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.cpp
// RUN: cd %t && not env WEAVEC_CACHE_DIR=%t/cache %weavec check f.cpp -- -std=c++20 > %t/check
// RUN: FileCheck %s --input-file=%t/check --check-prefix=ERRORS
// ERRORS: 'this->parts_' would keep a borrow of the parameter 'given', which is lent for the call only [weavec-safe:escape]
// ERRORS: note: fix (certain): declare it 'Given &&WEAVEC_ESCAPES ...given'
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.cpp -- -std=c++20 | FileCheck %s --check-prefix=FIX
// FIX: 1 error before, 0 after
// RUN: FileCheck %s --input-file=%t/f.cpp
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %t/f.cpp -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %t/f.cpp -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// OUT: {{^}}abc 3 7{{$}}
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

struct Part {
  virtual ~Part() = default;
  virtual int size() const = 0;
};
struct Text final : Part {
  std::string &out;
  int times;
  Text(std::string &out, int times) : out(out), times(times) {}
  int size() const override {
    out += "c";
    return static_cast<int>(out.size()) * times;
  }
};
struct Number final : Part {
  int value;
  explicit Number(int value) : value(value) {}
  int size() const override { return value; }
};
class Bus {
  std::vector<std::unique_ptr<Part>> parts_;

public:
  // CHECK: template <class Kind, class... Given> Kind &attach(Given &&WEAVEC_ESCAPES ...given) {
  template <class Kind, class... Given> Kind &attach(Given &&...given) {
    auto made = std::make_unique<Kind>(std::forward<Given>(given)...);
    Kind &part = *made;
    parts_.push_back(std::move(made));
    return part;
  }
};
int main() {
  std::string out = "ab";
  Bus bus;
  const Text &text = bus.attach<Text>(out, 1);
  const Number &number = bus.attach<Number>(7);
  const int size = text.size();
  std::printf("%s %d %d\n", out.c_str(), size, number.size());
}
