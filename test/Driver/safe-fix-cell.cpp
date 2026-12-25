// RFC 0049 (amendments 24 and 25): `weavec fix` shares by a `weavec::cell`
// what a local `std::make_shared` made and callbacks change, with its header:
// `write()` where it is changed and `read()` where it is read, and a reader
// for a loop over it; and passes a copy of a part of the object that a call
// may change. The program then does what it did.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/main.cpp
// RUN: cd %t && %weavec_cxx -std=c++20 -fno-weavec main.cpp -o before && ./before > before.txt && FileCheck %s --check-prefix=OUT < before.txt
// RUN: cd %t && %weavec fix main.cpp -- -std=c++20 -fweavec-safe 2>&1 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=MAIN < %t/main.cpp
// RUN: cd %t && %weavec_cxx -std=c++20 -fweavec-safe main.cpp -o after && ./after | cmp - before.txt
#include <functional>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

// FIX: no errors after
// MAIN: #include <weavec/cell.h>

struct Bus {
  std::vector<std::function<void(const std::string &)>> handlers;
  void on(std::function<void(const std::string &)> f) { handlers.push_back(std::move(f)); }
  void emit(const std::string &text) const {
    for (const auto &f : handlers)
      f(text);
  }
};
struct Tally {
  std::vector<std::string> seen;
  int total = 0;
  void add(const std::string &s) { seen.push_back(s); }
  std::size_t kinds() const { return seen.size(); }
};
class Index {
  std::vector<std::string> names;
  void add(const std::string &name) { names.push_back(name + "+"); }

public:
  // MAIN: add(std::string(names[0]));
  void again() { add(names[0]); }
  void put(std::string name) { names.push_back(std::move(name)); }
  void show() const {
    for (const std::string &name : names)
      std::cout << name << '\n';
  }
};

int main() {
  Bus bus;
  // MAIN: auto log = std::make_shared<weavec::cell<std::vector<std::string>>>();
  auto log = std::make_shared<std::vector<std::string>>();
  // MAIN: const auto out = std::make_shared<weavec::cell<std::ostringstream>>();
  const auto out = std::make_shared<std::ostringstream>();
  auto tally = std::make_shared<Tally>();
  // MAIN: log->write()->push_back(m);
  bus.on([log](const std::string &m) { log->push_back(m); });
  // MAIN: *out->write() << m << ';';
  // MAIN: tally->write()->add(m);
  // MAIN: tally->write()->total += 10;
  bus.on([out, tally](const std::string &m) {
    *out << m << ';';
    tally->add(m);
    tally->total += 10;
  });
  bus.emit("a");
  bus.emit("b");
  // MAIN: for (const auto log_read = log->read(); const auto &line : *log_read)
  for (const auto &line : *log)
    std::cout << line << '\n';
  // MAIN: << log->read()->back() << ' ' << out->read()->str()
  std::cout << log->back() << ' ' << out->str() << '\n';
  // MAIN: << tally->read()->total << ' ' << tally->read()->kinds() <<
  std::cout << tally->total << ' ' << tally->kinds() << '\n';
  Index index;
  index.put("n");
  index.again();
  index.show();
}
// OUT: a
// OUT-NEXT: b
// OUT-NEXT: b a;b;
// OUT-NEXT: 20 2
// OUT-NEXT: n
// OUT-NEXT: n+
