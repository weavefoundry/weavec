// RFC 0049 amendment 27: WEAVEC_ESCAPES on a parameter asks for it on those of
// its callers. A chain of them that ends in more errors than there were is
// taken out: what it began with only borrows.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.cpp && cp %s %t/g.cpp
// RUN: cd %t && not env WEAVEC_CACHE_DIR=%t/cache %weavec check f.cpp -- -std=c++20 | FileCheck %s --check-prefix=ERROR
// ERROR: the address of 'sheet' is kept by 'sheet_', and 'RowView' only borrows it
// ERROR: note: fix (certain): declare it 'const Sheet &WEAVEC_ESCAPES sheet'
// ERROR: weavec: 1 error
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.cpp -- -std=c++20 | FileCheck %s --check-prefix=FIX
// FIX: round 1: 1 edit in 1 file (1 certain, 0 likely); 1 error after
// FIX: round 2: 1 edit in 1 file (1 certain, 0 likely); 3 errors after
// FIX: round 3: 2 annotations withdrawn; 1 error after
// FIX: no edits in no files; 1 error before, 1 after
// RUN: diff %s %t/f.cpp
//
// One that ends well stays.
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix g.cpp -- -std=c++20 -DWELL | FileCheck %s --check-prefix=WELL
// WELL: 1 error before, 0 after
// RUN: FileCheck %s --input-file=%t/g.cpp
#include <string>
#include <vector>

struct Sheet {
  std::vector<int> cells;
};

class RowView {
public:
  // CHECK: RowView(const Sheet &WEAVEC_ESCAPES sheet, int row)
  RowView(const Sheet &sheet, int row) : sheet_(&sheet), row_(row) {}
  int first() const { return sheet_->cells.at(static_cast<std::size_t>(row_)); }

private:
  const Sheet *sheet_;
  int row_;
  std::string label_;
};

// CHECK: int total(const Sheet &WEAVEC_ESCAPES sheet) {
int total(const Sheet &sheet) {
  return RowView(sheet, 0).first() + RowView(sheet, 1).first();
}

#ifdef WELL
int one() {
  const Sheet sheet;
  return total(sheet);
}
#else
int one(Sheet sheet) { return total(sheet); }
int two(Sheet sheet) { return total(sheet) + 1; }
int three(Sheet sheet) { return total(sheet) + 2; }
#endif
