// RUN: not %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w %s 2>&1 | FileCheck %s
//
// RFC 0074: what `iterator-end` says to do. A key of another type than the
// map's, which `find` of a transparent map takes and `at` does not, is
// converted.
#include <functional>
#include <map>
#include <string>
#include <string_view>
int same(const std::map<std::string, int> &m, const std::string &name) {
  // CHECK: note: keep it in a local and ask first: 'if (it == m.end())', and leave or stop the program there; or use 'm.at(name)', which stops the program where there is none
  return m.find(name)->second;
}
int other(const std::map<std::string, int, std::less<>> &m,
          std::string_view name) {
  // CHECK: note: keep it in a local and ask first: 'if (it == m.end())', and leave or stop the program there; or use 'm.at(std::string(name))', which stops the program where there is none
  return m.find(name)->second;
}
