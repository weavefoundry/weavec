// RFC 0060 §2: a weavec::cell stops the program at a use that another one
// excludes, and the report names the caller, in every kind of build.
// RUN: %weavec_cxx -std=c++20 -g -O0 %s -o %t.o0 && %t.o0 fine
// RUN: not --crash %t.o0 write 2>&1 | FileCheck %s --check-prefix=WRITE
// RUN: %weavec_cxx -std=c++20 -g -O2 -fweavec-safe %s -o %t.o2 && %t.o2 fine
// RUN: not --crash %t.o2 write 2>&1 | FileCheck %s --check-prefix=WRITE
// RUN: not --crash %t.o2 read 2>&1 | FileCheck %s --check-prefix=READ
// RUN: not --crash %t.o2 twice 2>&1 | FileCheck %s --check-prefix=TWICE
// RUN: not --crash %t.o2 copy 2>&1 | FileCheck %s --check-prefix=COPY
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec/cell.h>

using List = std::shared_ptr<weavec::cell<std::vector<int>>>;

void add(const List &list, int value) {
  // WRITE: weavec: library-assertion at {{.*}}cell.cpp:[[#@LINE+3]]:{{[0-9]+}}: a weavec::cell is written while it is read
  // TWICE: weavec: library-assertion at {{.*}}cell.cpp:[[#@LINE+2]]:{{[0-9]+}}: a weavec::cell is written while it is written
  // COPY: weavec: library-assertion at {{.*}}cell.cpp:[[#@LINE+1]]:{{[0-9]+}}: a weavec::cell is written while it is read
  list->write()->push_back(value);
}
std::size_t size(const List &list) {
  // READ: weavec: library-assertion at {{.*}}cell.cpp:[[#@LINE+1]]:{{[0-9]+}}: a weavec::cell is read while it is written
  return list->read()->size();
}

int main(int argc, char **argv) {
  const std::string_view what = argc > 1 ? argv[1] : "";
  const List list =
      std::make_shared<weavec::cell<std::vector<int>>>(std::vector{1, 2, 3});
  const List &same = list;
  if (what == "write") {
    const auto view = list->read();
    for (int each : *view)
      add(same, each);
  } else if (what == "read") {
    const auto view = list->write();
    return static_cast<int>(size(same));
  } else if (what == "twice") {
    const auto view = list->write();
    add(same, 4);
  } else if (what == "copy") {
    // A copy of a reader is a reader, which outlives the first.
    const auto view = [&] {
      const auto first = list->read();
      return first;
    }();
    add(same, 4);
  }
  add(list, 4);
  const weavec::cell<std::vector<int>> copied = *list;
  list->set({});
  return size(list) == 0 && copied.read()->size() == 4 ? 0 : 1;
}
