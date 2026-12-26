// An object that holds a callable with a borrow of a local, given to a function
// that this file does not see: it may copy the callable into what outlives the
// local. The note says what to write (RFC 0053, amendment 105).
// RUN: not %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w %s 2>&1 | FileCheck %s
#include <functional>
#include <memory>
#include <vector>
#include <weavec/cell.h>
class Sheet {
public:
  void observe(std::function<void(int)> f) { observers_.push_back(std::move(f)); }
private:
  std::vector<std::function<void(int)>> observers_;
};
void execute(Sheet &sheet);
inline void seen(Sheet &sheet) { sheet.observe([](int) {}); }
int cell() { const auto total = std::make_shared<weavec::cell<int>>(0); Sheet sheet; sheet.observe([total](int v) { *total->write() += v; }); execute(sheet); return *total->read(); }
int body() { int total = 0; Sheet sheet; sheet.observe([&total](int v) { total += v; }); seen(sheet); return total; }
int none() { int total = 0; Sheet sheet; sheet.observe([&total](int v) { total += v; }); execute(sheet); return total; }
// CHECK-NOT: error:
// CHECK: [[@LINE-2]]:98: error: 'sheet' holds a callable that uses 'total', and 'execute' may keep a copy of it [weavec-safe:escape]
// CHECK-NEXT: int none()
// CHECK: note: capture by value what the callable needs ('[count]', '[p = std::move(p)]', a 'std::shared_ptr'), or a 'std::shared_ptr<weavec::cell<int>>' (weavec/cell.h) if it changes 'total'; or pass the callable itself, by reference to const, or define 'execute' where this file sees that it keeps none
// CHECK-NOT: error:
