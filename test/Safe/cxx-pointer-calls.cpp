// A pointer to a function that a member holds, called with a pointer into
// another object: its result is read as any call's is. (The compiler stopped
// here: it asked whether the function that is called is the library's.)
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify %s
// expected-no-diagnostics
#include <string>

using Factory = double *(*)(const char *, void *);
class Reader {
public:
  void make(const std::string &name) {
    double *made = factory_(name.c_str(), data_);
    last_ = *made;
  }
  void next(const std::string &name) { make(name); }

private:
  Factory factory_ = nullptr;
  void *data_ = nullptr;
  double last_ = 0;
};
void use(Reader &r) { r.next("x"); }
