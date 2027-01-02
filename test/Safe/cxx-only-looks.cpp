// RFC 0053, amendment 114: a function whose body only reads ends no borrow; a
// view that a function is only lent is not kept by what its lambda, or a
// function of the library that looks for it, does with it.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <weavec.h>
long fill(int fd, std::span<char> WEAVEC_BORROWED room);
class Parser {
public:
  std::span<char> prepare(std::size_t size);

private:
  std::string buffer_;
};
class Connection {
public:
  int fd() const { return fd_; }
  int counted();
  long receive(Parser &parser) const {
    const std::span<char> room = parser.prepare(4096);
    return fill(fd(), room);
  }
  long receive(Connection &other, Parser &parser) {
    const std::span<char> room = parser.prepare(4096);
    return fill(other.fd() + other.fd(), room);
  }

private:
  const int fd_ = -1;
  std::unique_ptr<Parser> parser_;
};

class Channels {
public:
  bool known(std::string_view WEAVEC_BORROWED name) const {
    return channels_.find(name) != channels_.end();
  }
  void drop(std::string_view WEAVEC_BORROWED name) {
    const auto found = channels_.find(name);
    if (found != channels_.end())
      channels_.erase(found);
  }

private:
  std::map<std::string, std::shared_ptr<int>, std::less<>> channels_;
};

struct Entry {
  std::string key;
  int value;
};
class Cache {
public:
  void set(std::string_view WEAVEC_BORROWED key, int value);
  void keep(std::string_view key);

private:
  std::list<Entry> entries_;
  std::unordered_map<std::string, std::list<Entry>::iterator> index_;
  std::vector<std::string_view> names_;
};
template <class Use> void with(Cache &cache, Use &&use) { use(cache); }
void sets(Cache &cache, std::string_view key) {
  with(cache, [&](Cache &c) { c.set(key, 1); });
}
void keeps(Cache &cache, std::string_view key) {
  with(cache, [&](Cache &c) { c.keep(key); });
}
void keeps(Cache &cache) {
  const std::string key = "a key that is long enough";
  with(cache, [&](Cache &c) { c.keep(key); }); // expected-error {{a borrow of 'key' is stored in 'cache', which outlives it}}
}

// A class with nothing but a reference to a string has no place for a view.
class Writer {
public:
  explicit Writer(std::string &out) : out_(out) {}
  void add(std::string_view text);

private:
  std::string &out_;
};
struct Table {
  int *rows;
};
void row(Table &table, Writer &writer, std::string_view name);
template <class Use> void table(const Use &use) {
  int rows = 0;
  Table made{&rows};
  use(made);
}
void rows(Writer &writer, std::string_view name) {
  table([&](Table &each) { row(each, writer, name); });
}

// The body of a function in the file says that it keeps nothing.
struct Services {
  int &count;
  std::function<void()> save;
};
class Commands {
public:
  explicit Commands(Services &services) : services_(services) {}
  void run(std::string &out) {
    Writer reply(out);
    execute(reply);
  }

private:
  void execute(Writer &) {}
  Services &services_;
};

// What a lambda returns is stored by the function that calls it.
template <class Use>
void put(std::vector<std::string_view> &out, const Use &use) {
  out.push_back(use());
}
std::size_t returned() {
  std::vector<std::string_view> all;
  {
    const std::string text = "a long text that is in a block";
    put(all, [&] { return std::string_view(text); });
  }
  return all[0].size(); // expected-error {{'all' points into 'text', whose lifetime has ended}}
}
template <class Use>
void give(std::vector<std::string_view> &out, const Use &use) {
  use([&](std::string_view s) { out.push_back(s); }); // expected-error {{the lambda keeps what 'use' gives it in 'out'}}
}
std::size_t handed() {
  std::vector<std::string_view> all;
  {
    const std::string text = "a long text that is in a block";
    give(all, [&](const auto &add) { add(text); });
  }
  return all[0].size(); // expected-error {{'all' points into 'text', whose lifetime has ended}}
}
