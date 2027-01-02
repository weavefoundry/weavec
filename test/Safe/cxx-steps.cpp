// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 54: a step of an iterator, a comparison of two and a
// container's `begin`, `size` or `at` run nothing of the program, whatever
// class the elements have, and end no borrow of an element's contents.

#include <algorithm>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct Person {
  std::string name;
  explicit Person(std::string n) : name(std::move(n)) {}
};

std::string longest(const std::vector<Person> &people) {
  std::string_view best;
  for (const auto &person : people)
    if (person.name.size() > best.size())
      best = person.name;
  return std::string(best);
}

std::string stepped(const std::vector<Person> &people) {
  std::string_view best;
  for (auto it = people.begin(); it != people.end(); ++it)
    if (it->name.size() > best.size())
      best = it->name;
  return std::string(best);
}

std::string assigned(std::vector<Person> &people) {
  std::string_view best = people[0].name;
  auto it = people.begin();
  it = people.begin() + 1;
  it += 1;
  return std::string(best) + it->name;
}

int owned(const std::list<std::unique_ptr<Person>> &people) {
  const Person *best = nullptr;
  for (const auto &person : people)
    if (best == nullptr || person->name > best->name)
      best = person.get();
  return best != nullptr ? 1 : 0;
}

int mapped(const std::map<std::string, std::unique_ptr<Person>> &people) {
  const Person *best = nullptr;
  for (const auto &[key, person] : people)
    if (best == nullptr || person->name > best->name)
      best = person.get();
  return best != nullptr ? 1 : 0;
}

int spanned(std::span<const std::unique_ptr<Person>> people) {
  const Person *best = nullptr;
  for (const auto &person : people)
    if (best == nullptr || person->name > best->name)
      best = person.get();
  return best != nullptr ? 1 : 0;
}

// A tree whose nodes have a constructor.
struct Node {
  std::vector<std::shared_ptr<Node>> kids;
  explicit Node(int) {}
  void visit(int n) {
    for (auto &kid : kids)
      kid->visit(n - 1);
  }
};

static thread_local std::vector<Person> mine;

int global() {
  const std::string &first = mine[0].name;
  std::size_t n = 0;
  for (const auto &person : mine)
    n += person.name.size();
  n += mine.size() + mine.at(1).name.size();
  return static_cast<int>(n + first.size());
}

// What makes, copies, compares or destroys an element runs its class's code.

struct Clears {
  int v;
  Clears(int n) : v(n) {}
  ~Clears() { mine.clear(); }
};

std::size_t destroys(std::vector<Clears> &them) {
  const std::string &first = mine[0].name;
  them.pop_back();
  return first.size(); // expected-error {{'first' points into the global 'mine', which the call to 'pop_back' may change}}
}

struct Less {
  Less() {}
  bool operator()(int a, int b) const {
    mine.clear();
    return a < b;
  }
};

std::size_t compares(const std::map<int, int, Less> &them) {
  const std::string &first = mine[0].name;
  int n = them.at(1);
  return n + first.size(); // expected-error {{'first' points into the global 'mine', which the call to 'at' may change}}
}

struct Plain {
  int *p;
  Plain(int) : p(nullptr) { mine.clear(); }
};

std::size_t makes() {
  std::optional<Plain> one;
  const std::string &first = mine[0].name;
  one.emplace(1);
  return first.size(); // expected-error {{'first' points into the global 'mine', which the call to 'emplace' may change}}
}

std::size_t copies(std::vector<Person> &a, std::vector<Person> &b) {
  const std::string &first = mine[0].name;
  std::copy(a.begin(), a.end(), b.begin());
  return first.size(); // expected-error {{'first' points into the global 'mine', which the call to 'copy' may change}}
}

std::size_t copiesByPointer(Person (&a)[2], Person (&b)[2]) {
  const std::string &first = mine[0].name;
  std::copy(&a[0], &a[1], &b[0]);
  return first.size(); // expected-error {{'first' points into the global 'mine', which the call to 'copy' may change}}
}

struct Writes {
  std::string &s;
  explicit Writes(std::string &t) : s(t) {}
  ~Writes() { s.clear(); }
};

char reset() {
  std::string t = "abc";
  std::optional<Writes> one(t);
  const char &c = t[0];
  one.reset();
  return c; // expected-error {{'c' points into 't', which 'reset' may have changed}}
}
