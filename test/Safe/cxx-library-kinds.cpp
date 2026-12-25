// RFC 0053 §5 (amendment): what a library class holds is what its type
// arguments, its public members or its attributes say, never the pointers of
// its implementation: an object with a mutex, a path, a map or an error code
// is no view. A class of the program that holds a view in one of them is.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <charconv>
#include <condition_variable>
#include <filesystem>
#include <future>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>
#include <vector>

class Cache {
  mutable std::mutex mutex_;
  std::condition_variable_any ready_;
  int hits_ = 0;

public:
  int hits() const {
    const std::lock_guard lock(mutex_);
    return hits_;
  }
};
std::optional<std::shared_ptr<Cache>> cache() {
  return std::make_shared<Cache>();
}
struct Reentrant {
  std::recursive_mutex mutex;
};
std::optional<std::unique_ptr<Reentrant>> reentrant() {
  return std::make_unique<Reentrant>();
}
std::variant<int, std::unique_ptr<Cache>> either() {
  return std::make_unique<Cache>();
}

struct Base {
  virtual ~Base() = default;
};
struct Files : Base {
  std::filesystem::path root;
  std::error_code last;
  std::map<int, std::string> names;
  std::set<std::string> seen;
  std::list<int> order;
  explicit Files(std::filesystem::path path) : root(std::move(path)) {}
};
std::filesystem::path current();
std::unique_ptr<Base> files() { return std::make_unique<Files>(current()); }

struct Table;
struct Value {
  std::variant<double, std::string, std::shared_ptr<Table>> data;
};
struct Table {
  std::vector<std::pair<std::string, Value>> entries;
  std::map<std::string, Value> index;
};
class Closure : public Base {
public:
  explicit Closure(std::string name) : name_(std::move(name)) {}

private:
  std::string name_;
  std::vector<Value> captured_;
};
std::shared_ptr<Closure> closure(std::string name) {
  return std::make_shared<Closure>(std::move(name));
}

// A constructor that copies the characters keeps no borrow of them.
struct Scan : Base {
  std::string from;
  explicit Scan(std::string_view text) : from(text) {}
};
std::unique_ptr<Base> scan(std::string_view text) {
  return std::make_unique<Scan>(text);
}

struct Job {
  std::vector<std::shared_ptr<const Table>> tables;
};
std::unique_ptr<Base> begin(const Table &table, std::string_view from);
void start(const Job &job) {
  std::vector<std::unique_ptr<Base>> sources;
  for (const auto &table : job.tables)
    sources.push_back(files());
}

class Queue {
  std::mutex mutex_;
  std::condition_variable ready_;
  int items_ = 0;
  void drop(std::unique_lock<std::mutex> &) { --items_; }

public:
  void takeAndWait() {
    std::unique_lock lock(mutex_);
    drop(lock);
    ready_.wait(lock, [this] { return items_ > 0; });
  }
};

// The neighbors: a view, however a library class holds it.
struct Named {
  std::map<int, std::string_view> names;
};
Named named() {
  std::string text = "a";
  Named result;
  result.names.emplace(1, text);
  return result; // expected-error {{[weavec-safe:escape]}} expected-note {{what 'Named' borrows is in the member 'names' of 'Named', a 'std::map<int, std::string_view>'}}
}
struct Shown : Base {
  std::string_view text;
  explicit Shown(std::string_view given) : text(given) {}
};
std::unique_ptr<Shown> shown() {
  std::string text = "a";
  return std::make_unique<Shown>(text); // expected-error {{what is returned points into 'text', which does not outlive the function [weavec-safe:escape]}} expected-note {{what 'std::unique_ptr<Shown>' borrows is in the member 'text' of 'Shown', a 'std::string_view'}}
}
std::unique_ptr<Base> hidden(std::string_view text) {
  return std::make_unique<Shown>(text); // expected-error {{[weavec-safe:escape]}}
}
// Its members are public, and one of them is a pointer.
std::from_chars_result parsed() {
  std::string text = "12";
  int value = 0;
  return std::from_chars(text.data(), text.data() + text.size(), value); // expected-error {{[weavec-safe:escape]}}
}
std::size_t list() {
  std::list<std::string_view> views;
  {
    std::string text = "a";
    views.push_back(text);
  }
  return views.front().size(); // expected-error {{'views' points into 'text', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
