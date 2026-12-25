// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify %s
// expected-no-diagnostics
//
// RFC 0053 amendment 84: views into the object's own parts, in a class that
// nothing copies or moves and whose functions change no part that a view
// points into: names interned in a deque, a lexer that owns its text, a table
// emptied before its text is replaced.
#include <algorithm>
#include <any>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

class Interner {
public:
  Interner() = default;
  Interner(const Interner &) = delete;
  Interner &operator=(const Interner &) = delete;
  int intern(std::string_view s) {
    if (auto it = ids_.find(s); it != ids_.end())
      return it->second;
    const std::string &stored = strings_.emplace_back(s);
    const int id = static_cast<int>(strings_.size()) - 1;
    ids_.emplace(stored, id);
    return id;
  }
  std::string_view name(int id) const { return strings_.at(id); }
  const std::string &full(int id) const { return strings_.at(id); }
  void clear() {
    ids_.clear();
    strings_.clear();
  }

private:
  std::deque<std::string> strings_;
  std::unordered_map<std::string_view, int> ids_;
};

class Boxed {
public:
  Boxed() = default;
  Boxed(const Boxed &) = delete;
  Boxed &operator=(const Boxed &) = delete;
  int intern(std::string_view s) {
    if (auto it = ids_.find(s); it != ids_.end())
      return it->second;
    strings_.push_back(std::make_unique<std::string>(s));
    ids_.emplace(*strings_.back(), 1);
    ids_[*strings_.back()] = 2;
    return 1;
  }

private:
  std::vector<std::unique_ptr<std::string>> strings_;
  std::unordered_map<std::string_view, int> ids_;
};

class Ordered {
public:
  Ordered() = default;
  Ordered(const Ordered &) = delete;
  Ordered &operator=(const Ordered &) = delete;
  std::string_view intern(std::string_view s) {
    const auto [it, made] = all_.insert(std::string(s));
    if (made)
      order_.push_back(*it);
    return *it;
  }
  std::size_t total() const {
    std::size_t n = 0;
    for (std::string_view s : order_)
      n += s.size();
    return n;
  }

private:
  std::set<std::string> all_;
  std::vector<std::string_view> order_;
};

class Words {
public:
  explicit Words(std::string text) : text_(std::move(text)) { split(); }
  Words(const Words &) = delete;
  Words &operator=(const Words &) = delete;
  std::size_t count() const { return words_.size(); }
  void load(std::string text) {
    words_.clear();
    text_ = std::move(text);
    split();
  }

private:
  void split() {
    std::size_t at = 0;
    while (at < text_.size()) {
      std::size_t end = text_.find(' ', at);
      if (end == std::string::npos)
        end = text_.size();
      words_.push_back(std::string_view(text_).substr(at, end - at));
      at = end + 1;
    }
  }
  std::string text_;
  std::vector<std::string_view> words_;
};

class Cursor {
public:
  explicit Cursor(std::string text) : text_(std::move(text)), rest_(text_) {}
  Cursor(const Cursor &) = delete;
  Cursor &operator=(const Cursor &) = delete;
  bool next() {
    if (rest_.empty())
      return false;
    rest_.remove_prefix(1);
    return true;
  }
  void reset(std::string text) {
    rest_ = {};
    text_ = std::move(text);
    rest_ = text_;
  }

private:
  std::string text_;
  std::string_view rest_;
};

struct Token {
  int kind;
  std::string_view text;
};

class Tokens {
public:
  explicit Tokens(std::string text) {
    text_ = std::move(text);
    tokens_.push_back({1, text_});
  }
  Tokens(const Tokens &) = delete;
  Tokens &operator=(const Tokens &) = delete;
  std::size_t size() const { return tokens_.size(); }

private:
  std::string text_;
  std::vector<Token> tokens_;
};

struct Item {
  std::string name;
  int n = 0;
};

class Items {
public:
  Items() = default;
  Items(const Items &) = delete;
  Items &operator=(const Items &) = delete;
  void add(std::string name) {
    items_.push_back({std::move(name), 0});
    byName_[items_.back().name] = items_.size() - 1;
  }
  void bump(std::string_view name) {
    if (auto it = byName_.find(name); it != byName_.end())
      items_[it->second].n++;
  }

private:
  std::deque<Item> items_;
  std::map<std::string_view, std::size_t> byName_;
};

class Pointers {
public:
  Pointers() = default;
  Pointers(const Pointers &) = delete;
  Pointers &operator=(const Pointers &) = delete;
  void add(std::string name) {
    auto [it, made] = items_.try_emplace(std::move(name), 1);
    if (made)
      order_.push_back(&*it);
  }
  int sum() const {
    int n = 0;
    for (const auto *each : order_)
      n += each->second;
    return n;
  }

private:
  std::unordered_map<std::string, int> items_;
  std::vector<const std::pair<const std::string, int> *> order_;
};

class Lexer {
public:
  explicit Lexer(std::string source)
      : source_(std::move(source)), rest_(source_) {}
  Lexer(const Lexer &) = delete;
  Lexer &operator=(const Lexer &) = delete;
  enum class Kind { word, end };
  struct Token {
    Kind kind;
    std::string_view text;
  };
  std::optional<Token> next() {
    if (rest_.empty())
      return std::nullopt;
    const auto n = std::min(rest_.find(' '), rest_.size());
    Token t{Kind::word,
            std::string_view(source_).substr(source_.size() - rest_.size(), n)};
    rest_.remove_prefix(n);
    return t;
  }
  bool done() const { return rest_.empty(); }

private:
  std::string source_;
  std::string_view rest_;
};

class Numbers {
public:
  explicit Numbers(std::vector<int> v) : v_(std::move(v)), s_(v_) {}
  Numbers(const Numbers &) = delete;
  Numbers &operator=(const Numbers &) = delete;
  int sum() const {
    int n = 0;
    for (int x : s_)
      n += x;
    return n;
  }

private:
  std::vector<int> v_;
  std::span<const int> s_;
};

class Symbols {
public:
  Symbols() = default;
  Symbols(const Symbols &) = delete;
  Symbols &operator=(const Symbols &) = delete;
  std::string_view add(std::string_view s) { return text_.emplace_back(s); }

private:
  std::deque<std::string> text_;
};

class Table {
public:
  Table() = default;
  Table(const Table &) = delete;
  Table &operator=(const Table &) = delete;
  int id(std::string_view s) {
    if (auto it = ids_.find(s); it != ids_.end())
      return it->second;
    const std::string_view kept = symbols_.add(s);
    return ids_.emplace(kept, static_cast<int>(ids_.size())).first->second;
  }

private:
  Symbols symbols_;
  std::unordered_map<std::string_view, int> ids_;
};

class Pair {
public:
  Pair() = default;
  Pair(const Pair &) = delete;
  Pair &operator=(const Pair &) = delete;
  void add() {
    d.emplace_back("s");
    it = {d.back(), 1};
  }

private:
  std::deque<std::string> d;
  std::pair<std::string_view, int> it;
};

class Maybe {
public:
  Maybe() = default;
  Maybe(const Maybe &) = delete;
  Maybe &operator=(const Maybe &) = delete;
  void add() {
    d.emplace_back("s");
    it = d.back();
  }

private:
  std::deque<std::string> d;
  std::optional<std::string_view> it;
};

class Set {
public:
  Set() = default;
  Set(const Set &) = delete;
  Set &operator=(const Set &) = delete;
  void add() {
    d.emplace_back("s");
    it.emplace(d.back());
  }

private:
  std::deque<std::string> d;
  std::set<std::string_view> it;
};

class Assigned {
public:
  Assigned() {
    d = "x";
    v = d;
  }
  Assigned(const Assigned &) = delete;
  Assigned &operator=(const Assigned &) = delete;

private:
  std::string_view v;
  std::string d;
};

struct B {
  std::string d;
  void set() { d = "x"; }
};

class Member {
public:
  Member() {
    b.set();
    v = b.d;
  }
  Member(const Member &) = delete;
  Member &operator=(const Member &) = delete;

private:
  B b;
  std::string_view v;
};

class Refilled {
public:
  Refilled() = default;
  Refilled(const Refilled &) = delete;
  Refilled &operator=(const Refilled &) = delete;
  void set() { v.push_back(d); }
  void f(std::string s) {
    v.clear();
    d = std::move(s);
    set();
  }
  void g() {
    v = {};
    d.clear();
  }
  void h() {
    v = std::vector<std::string_view>();
    d = "x";
  }

private:
  std::string d;
  std::vector<std::string_view> v;
};

class Default {
  std::string text_ = "x";
  std::string_view view_ = text_;

public:
  Default() = default;
  Default(const Default &) = delete;
  Default &operator=(const Default &) = delete;
  std::size_t size() const { return view_.size(); }
};
