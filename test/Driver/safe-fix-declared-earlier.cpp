// RFC 0049 (amendment 35): `weavec fix` moves a declaration that is destroyed
// before an object that refers to it to before that object.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/main.cpp
// RUN: cd %t && not %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe main.cpp 2>&1 | FileCheck %s --check-prefix=NOTE
// RUN: cd %t && %weavec fix main.cpp -- -std=c++20 -fweavec-safe 2>&1 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=MAIN < %t/main.cpp
// RUN: cd %t && %weavec_cxx -std=c++20 -fweavec-safe main.cpp -o after && ./after | FileCheck %s --check-prefix=OUT
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// NOTE: error: 'log' is destroyed before 'sheet', whose destructor may use it
// NOTE: fix (certain): declare 'log' before 'sheet'
// FIX: no errors after

struct Part {
  virtual ~Part() = default;
  virtual int value() const = 0;
};
class Sheet {
  std::vector<std::unique_ptr<Part>> parts_;
  std::vector<std::function<void(const std::string &)>> observers_;

public:
  void observe(std::function<void(const std::string &)> f) {
    observers_.push_back(std::move(f));
  }
  void set(const std::string &text) const {
    for (const auto &each : observers_)
      each(text);
  }
};

int main() {
  // MAIN: {{^}}  std::vector<std::string> log;
  // MAIN-NEXT: {{^}}  Sheet sheet;
  // MAIN-NOT: std::vector<std::string> log;
  Sheet sheet;
  const int start = 2;
  std::vector<std::string> log;
  sheet.observe([&log](const std::string &text) { log.push_back(text); });
  sheet.set("a");
  sheet.set("b");
  // OUT: 2 2
  std::cout << log.size() << ' ' << start << '\n';
}
