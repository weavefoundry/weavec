// RFC 0049 §6, RFC 0053 amendment 51: `weavec fix` marks a file that ends
// with no error, after the `#if` that includes weavec.h; and the survey
// reads what a member function does as the check does.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/a.cpp
// RUN: cd %t && %weavec check a.cpp -- -std=c++20 | FileCheck %s --check-prefix=NONE
// RUN: cd %t && %weavec fix a.cpp -- -std=c++20 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=MARK < %t/a.cpp
// RUN: cd %t && %weavec check a.cpp -- -std=c++20 | FileCheck %s --check-prefix=NONE
#include <memory>
#include <vector>
#if __has_include(<weavec.h>)
#include <weavec.h>
#endif

class Rooms {
public:
  int &add(int n) {
    rooms.push_back(std::make_unique<int>(n));
    return *rooms.back();
  }

private:
  std::vector<std::unique_ptr<int>> rooms;
};

int main() {
  Rooms rooms;
  int &hall = rooms.add(1);
  int &cellar = rooms.add(2);
  return hall + cellar - 3;
}

// NONE: weavec: no errors
// FIX: marked 1 file WEAVEC_SAFE_FILE
// FIX: no errors before, 0 after
// MARK: #include <weavec.h>
// MARK-NEXT: #endif
// MARK-NEXT: WEAVEC_SAFE_FILE
