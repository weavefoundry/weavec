// RFC 0053, amendment 113: a class of a member that the file only names
// (`std::vector<Holder<std::string_view>>` with no member function used) is
// read as in a file that uses it: the class holds views.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <memory>
#include <string>
#include <string_view>
#include <vector>
template <class T> struct Holder {
  T value;
};
class Names {
public:
  Names();
  ~Names();
  void keep(std::string_view name);
  std::string last() const;

private:
  std::vector<Holder<std::string_view>> names_;
};
std::string last(int count) {
  Names names;
  names.keep("a name that is long enough " + std::to_string(count));
  return names.last(); // expected-error {{'names' points into a temporary}}
}
class Numbers {
public:
  Numbers();
  ~Numbers();
  void add(std::string_view name);
  int last() const;

private:
  std::vector<Holder<int>> numbers_;
};
int number(int count) {
  Numbers numbers;
  numbers.add("a name that is long enough " + std::to_string(count));
  return numbers.last();
}
// One that cannot be made, or that never ends, is left as it is.
template <class T> struct Large {
  static_assert(sizeof(T) > 100);
  T value;
};
template <int N> struct Deep {
  Deep<N + 1> *next;
  Deep<N + 2> *other;
};
struct Unused {
  std::vector<Large<int>> *large = nullptr;
  std::unique_ptr<Holder<void>> *empty = nullptr;
  std::vector<Deep<0>> *deep = nullptr;
};
int unused() {
  const Unused all;
  return all.large == nullptr ? 0 : 1;
}
