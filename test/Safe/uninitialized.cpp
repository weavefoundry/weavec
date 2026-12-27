// RFC 0051 amendment 29 in C++: a local, and a member that a constructor reads
// before it is made.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <string>

int length(bool named, const std::string &name) {
  std::size_t n;
  if (named) // expected-error {{variable 'n' is used uninitialized whenever 'if' condition is false}}
    n = name.size();
  return static_cast<int>(n);
}

class Range {
public:
  explicit Range(int size)
      : begin_(end_ - size), // expected-error {{field 'end_' is uninitialized when used here}}
        end_(size) {}
  int size() const { return end_ - begin_; }

private:
  int begin_;
  int end_;
};

int total(int n) {
  int sum = 0;
  int last;
  for (int i = 0; i < n; ++i) {
    last = i;
    sum += last;
  }
  return sum + Range(n).size();
}
