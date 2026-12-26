// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0053, amendment 100: a member function that is given a view may keep it only
// where a member can hold one of its type. A stream and a callable that is stored
// as such (which is `escape` where it is stored) hold none.

#include <weavec.h>
#include <functional>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>
class Shell {
public:
  explicit Shell(std::ostream &out) : out_(out) {}
  bool run(std::string_view line);
private:
  std::ostream &out_;
  std::function<void(int)> watch_;
};
void loop() {
  Shell shell(std::cout);
  std::string line;
  while (std::getline(std::cin, line) && shell.run(line))
    ;
}
// One that can hold the view it is given does.
class Keeping {
public:
  explicit Keeping(std::ostream &out) : out_(out) {}

  bool add(std::string_view line);
private:
  std::ostream &out_;
  std::vector<std::string_view> lines_;
  std::function<void(int)> watch_;
};
void keeping() {
  Keeping shell(std::cout);
  std::string line;
  while (std::getline(std::cin, line) && shell.add(line)) // expected-error {{'shell' was taken from 'line' before the call to 'getline', which may change what 'line' owns [weavec-safe:stale-borrow]}}
    ;
}
