// What the standard library keeps and changes of what it is given, read from
// its classes' type arguments and from the table, not from the reference its
// template takes it by (RFC 0053, amendments 23 to 26): a view made from a
// vector, a copy, a format or an algorithm that only reads changes nothing;
// `map[key]` is in the map; an iterator into a container is no borrow the
// container keeps; a part made from an argument of its own type is a copy.
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <expected>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <variant>
#include <vector>
#include <weavec.h>

struct Foo {
  std::vector<int> v;
  std::string s;
};
void use(const auto &...) {}

//===-- What a call changes -----------------------------------------------===//

// A view of the elements, made by its constructor, a range adaptor or an
// algorithm that reads.
int total(std::span<const int> s);
int views(std::vector<int> &v) {
  int &first = v[0];
  int sum = total(v);
  std::span<int> all(v);
  all[0] = 3;
  for (int x : v | std::views::filter([](int i) { return i > 1; }))
    sum += x;
  for (int x : std::views::reverse(v))
    sum += x;
  if (std::ranges::find(v, 3) != v.end())
    sum += int(std::ranges::count(v, 3));
  first = sum;
  return first;
}
// Sorting moves the elements and frees none; what an element owns may move.
void sorts(std::vector<std::string> &v) {
  std::string &first = v[0];
  std::string_view text = v[0];
  std::ranges::sort(v);
  first += "x";
  use(text); // expected-error {{'text' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
}
// A callable that takes an element it can change may change what it owns.
void counts(std::vector<std::string> &v) {
  std::string_view text = v[0];
  auto n = std::ranges::count_if(v, [](const std::string &s) { return s.empty(); });
  use(text, n);
  n = std::ranges::count_if(v, [](std::string &s) { s += "a longer string"; return true; });
  use(text, n); // expected-error {{'text' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
}
void countsGeneric(std::vector<std::string> &v) {
  std::string_view text = v[0];
  auto n = std::ranges::count_if(v, [](auto &s) { s += "a longer string"; return true; });
  use(text, n); // expected-error {{'text' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
}
void changes(std::vector<int> &v) {
  int &a = v[0];
  std::vector<int> other;
  std::ranges::swap(v, other);
  a = 1; // expected-error {{'a' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  int &b = v[0];
  std::erase(v, 3);
  b = 1; // expected-error {{'b' was taken from 'v' before the call to 'erase', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  int &c = v[0];
  std::ranges::for_each(v, [&](int x) { v.push_back(x); }); // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
  c = 1; // expected-error {{'c' was taken from 'v' before the call of the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
}
// Copies: into a constructor, an element, a pair, an object on the heap.
void copies(Foo &foo, std::vector<Foo> &all) {
  int &first = foo.v[0];
  std::optional<Foo> maybe(foo);
  all.emplace_back(foo);
  auto pair = std::make_pair(foo, 1);
  auto shared = std::make_shared<Foo>(foo);
  auto unique = std::make_unique<Foo>(foo);
  auto reference = std::ref(foo);
  first = 2;
}
// But a constructor of the program may change what it is given.
struct Taker {
  std::vector<int> &v;
  Taker(std::vector<int> &given) : v(given) { given.push_back(1); }
};
void takers(std::vector<int> &v, std::vector<Taker> &all) {
  int &a = v[0];
  auto unique = std::make_unique<Taker>(v);
  a = 1; // expected-error {{'a' was taken from 'v' before the call to 'make_unique', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  int &b = v[0];
  std::optional<Taker> maybe(std::in_place, v);
  b = 1; // expected-error {{'b' was taken from 'v' before the call to 'optional', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  int &c = v[0];
  all.emplace_back(v); // expected-error {{'all' would keep a borrow of the parameter 'v', which is lent for the call only [weavec-safe:escape]}}
  c = 1; // expected-error {{'c' was taken from 'v' before the call to 'emplace_back', which may change what 'v' owns [weavec-safe:stale-borrow]}}
}
// An inserter changes its container when it is written, not when it is made.
void inserters(std::vector<int> &v, const std::vector<int> &from) {
  auto out = std::back_inserter(v);
  int &a = v[0];
  *out = 3;
  a = 1; // expected-error {{'a' points into 'v', which the call to 'operator=' may reach through '* out' [weavec-safe:stale-borrow]}}
  int &b = v[0];
  std::copy(from.begin(), from.end(), out);
  b = 1; // expected-error {{'b' points into 'v', which the call to 'copy' may reach through 'out' [weavec-safe:stale-borrow]}}
}

//===-- Where a result points ---------------------------------------------===//

void keys(std::map<std::string, std::string> &m, std::map<int, int> &n) {
  std::string &value = m["key"];
  value += "x";
  int &number = n[4];
  number++;
  m.erase("key");
  value += "y"; // expected-error {{'value' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
}
// (A function that is called may return its argument.)
std::function<const std::string &(const std::string &)> pass();
void passes() {
  auto f = pass();
  const std::string &r = f("abc");
  use(r); // expected-error {{'r' points into a temporary 'std::basic_string<char>', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
std::vector<int>::iterator found() {
  std::vector<int> v{1};
  return std::ranges::find(v, 1); // expected-error {{what is returned points into 'v', which does not outlive the function [weavec-safe:escape]}}
}
// The nodes of a map and a list are behind pointers to a base: what they own
// is read from the container's type arguments.
Foo &pick(std::map<std::string, Foo> &m);
Foo &pick(std::list<Foo> &m);
void nodes(std::map<std::string, Foo> &m, std::list<Foo> &l) {
  Foo &a = pick(m);
  m.clear();
  a.s = "x"; // expected-error {{'a' points into 'm', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  Foo &b = pick(l);
  l.clear();
  b.s = "x"; // expected-error {{'b' points into 'l', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
// A view reached through `operator->` is where it points, not in its holder.
std::string_view tail(std::optional<std::string_view> line) {
  const auto rest = std::optional(line->substr(1));
  return rest->substr(1);
}

//===-- What an object keeps ----------------------------------------------===//

// A place in a container of views is no borrow it keeps.
void positions(std::vector<std::string_view> &w, std::set<std::string_view> s,
               std::map<std::string_view, int> m, std::list<std::string_view> l,
               std::vector<const int *> p, std::string_view text) {
  w.erase(w.begin());
  w.insert(w.begin(), text);
  w.emplace(w.begin(), text);
  for (auto it = w.begin(); it != w.end();)
    if (it->empty())
      it = w.erase(it);
    else
      ++it;
  s.erase(s.begin());
  if (auto it = m.find("x"); it != m.end())
    m.erase(it);
  l.splice(l.begin(), l, std::prev(l.end()));
  p.erase(p.begin(), p.end());
  use(w, s, m, l, p);
}
void stale(std::vector<std::string_view> w) {
  auto it = w.begin();
  w.erase(w.begin());
  use(*it); // expected-error {{'it' points into 'w', which 'erase' may have changed [weavec-safe:stale-borrow]}}
}
class Names {
  std::vector<std::string_view> names;
public:
  void drop() { names.erase(names.begin()); }
};
// Elements from another container point where its elements do.
void inserted() {
  std::vector<std::string_view> w;
  {
    std::string s = "x";
    std::vector<std::string_view> u;
    u.push_back(s);
    w.insert(w.end(), u.begin(), u.end());
  }
  use(w); // expected-error {{'w' points into 'u', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
void insertedThrough() {
  std::vector<std::string_view> w;
  {
    std::string s = "x";
    std::vector<std::string_view> u{s};
    std::ranges::copy(u, std::back_inserter(w));
  }
  use(w); // expected-error {{'w' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
// Braces: the container copies the elements, not the array.
void braces(std::vector<std::string_view> w) {
  w = {"x", "y"};
  w.assign({"p", "q"});
  use(w);
  {
    std::string s = "q";
    w = {s, "x"};
  }
  use(w); // expected-error {{'w' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
// A place in a local container is part of it.
void through() {
  std::map<std::string, std::string_view> m;
  std::vector<const int *> v(1);
  {
    std::string s = "q";
    m["a"] = s;
    int x = 1;
    v[0] = &x;
  }
  use(m); // expected-error {{'m' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
  use(*v[0]); // expected-error {{'v' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

struct Error {
  std::string message;
  int code;
};
struct Command {
  std::string_view name;
  std::span<const std::string_view> arguments;
};
struct Ref {
  const std::string &r;
};
// A variant's alternative, an unexpected's error and a pair's part are
// copies of what has their type.
std::variant<Command, Error> parse(std::string_view s) {
  if (s.empty())
    return Error{"empty", 1};
  Error other{"other", 2};
  if (s == "a")
    return other;
  return Command{s, {}};
}
std::expected<Command, Error> parseExpected(std::string_view s) {
  if (s.empty())
    return std::unexpected(Error{"empty", 1});
  return Command{s, {}};
}
std::variant<Ref, Error> alternative() { return Error{"x", 1}; }
std::pair<std::string_view, std::string> split(std::string_view s) {
  std::string t(s);
  if (t.empty())
    return {s, t};
  return std::make_pair(s, t);
}
std::variant<Command, Error> commandOfLocal() {
  std::string s = "abc";
  return Command{s, {}}; // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
// An alternative of another type is made from it, and may be a view of it.
std::variant<std::string_view, std::vector<int>> converted() {
  std::string s = "abc";
  return s; // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
std::expected<std::string_view, std::string> convertedExpected() {
  std::string s = "abc";
  return s; // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
std::pair<std::string_view, std::string> pairOfLocal() {
  std::string s = "abc";
  return {s, s}; // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
struct Token {
  std::string_view text;
  std::string own;
};
struct Made {
  std::string own;
  std::string_view text;
  Made(std::string o, std::string_view t) : own(std::move(o)), text(t) {}
};
void elements(std::vector<Token> &v, std::string_view s) {
  std::string t(s);
  v.emplace_back(s, t);
  v.push_back({s, t});
}
std::map<std::string, std::string_view> mapped(std::string_view s) {
  std::map<std::string, std::string_view> m;
  std::string k(s);
  m[k] = s;
  m.emplace(k, s);
  m.insert_or_assign(k, s);
  m.try_emplace(k, s);
  return m;
}
std::unique_ptr<Made> made(std::string_view v) {
  std::string s = "q";
  return std::make_unique<Made>(s, v);
}
std::unique_ptr<Made> madeOfLocal() {
  std::string s = "q";
  return std::make_unique<Made>("a", s); // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
void elementsOfLocal() {
  std::vector<Token> w;
  std::map<std::string, std::string_view> m;
  std::map<std::string_view, int> n;
  {
    std::string s = "q";
    w.emplace_back(s, "z");
    m.try_emplace("a", s);
    n.emplace(s, 1);
  }
  use(w); // expected-error {{'w' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
  use(m); // expected-error {{'m' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
  use(n); // expected-error {{'n' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
