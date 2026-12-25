// RFC 0049 (amendments 24 to 26): the forms that the notes of
// cxx-accepted-forms.cpp name are accepted, and do what the rejected ones
// said: a callback takes the loop that runs it, a member function takes a key
// and finds the element again, what several owners change is a `weavec::cell`,
// and an object keeps where its text is, not a view of it.
// RUN: %weavec_cxx -std=c++20 -O1 -fweavec-safe %s -o %t && %t | FileCheck %s
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <weavec/cell.h>

class EventLoop {
public:
  void post(std::function<void(EventLoop &)> f) { ready.push_back(std::move(f)); }
  void on(const std::string &e, std::function<void(EventLoop &, const std::string &)> f) {
    handlers[e].push_back(std::move(f));
  }
  void emit(const std::string &e, const std::string &text) {
    if (const auto it = handlers.find(e); it != handlers.end()) {
      const auto now = it->second;
      for (const auto &f : now)
        f(*this, text);
    }
  }
  void run() {
    while (!ready.empty() && !stopped) {
      const auto now = std::move(ready);
      ready.clear();
      for (const auto &f : now)
        f(*this);
    }
  }
  void stop() { stopped = true; }

private:
  std::vector<std::function<void(EventLoop &)>> ready;
  std::map<std::string, std::vector<std::function<void(EventLoop &, const std::string &)>>> handlers;
  bool stopped = false;
};

struct Rec {
  std::string name;
  int n = 0;
};
class Table {
  std::unordered_map<std::string, Rec> byKey;
  void remove(const std::string &key) { byKey.erase(key); }
  void touch(const std::string &key) {
    byKey["count"].n += byKey[key].n;
  }

public:
  void put(const std::string &k, int n) { byKey[k] = Rec{k, n}; }
  bool removeFirst(int n) {
    for (const auto &[key, rec] : byKey)
      if (rec.n == n) {
        const std::string found = key;
        touch(found);
        remove(found);
        return true;
      }
    return false;
  }
  std::size_t size() const { return byKey.size(); }
};

struct Account {
  std::string owner;
  std::vector<std::string> log;
  void add(std::string s) { log.push_back(std::move(s)); }
};
void change(const std::shared_ptr<weavec::cell<Account>> &a) {
  a->write()->add("x");
  a->write()->owner = "y";
}

class Node : public std::enable_shared_from_this<Node> {
  std::string name;
  weavec::cell<std::weak_ptr<const Node>> parent;
  weavec::cell<std::vector<std::shared_ptr<Node>>> children;

public:
  explicit Node(std::string n) : name(std::move(n)) {}
  void add(std::shared_ptr<Node> child) const {
    child->parent.set(weak_from_this());
    children.write()->push_back(std::move(child));
  }
  std::string path() const {
    const auto up = parent.get().lock();
    return up ? up->path() + "/" + name : name;
  }
};

class Doc {
  struct Word {
    std::size_t at, size;
  };
  std::string text;
  std::vector<Word> words;

public:
  explicit Doc(std::string t) : text(std::move(t)) {
    for (std::size_t at = 0; at < text.size();) {
      const std::size_t end = std::min(text.find(' ', at), text.size());
      words.push_back({at, end - at});
      at = end + 1;
    }
  }
  std::string_view word(std::size_t i) const {
    return std::string_view(text).substr(words[i].at, words[i].size);
  }
};
struct Grid {
  std::vector<int> cells;
  std::size_t width;
  std::span<int> row(std::size_t i) { return std::span(cells).subspan(i * width, width); }
};
struct Names {
  std::vector<std::string> all;
  std::map<std::string, std::size_t, std::less<>> index;
  void add(std::string s) {
    index[s] = all.size();
    all.push_back(std::move(s));
  }
};

int main() {
  EventLoop loop;
  loop.on("data", [](EventLoop &l, const std::string &text) {
    std::cout << "data " << text << '\n';
    l.post([](EventLoop &again) { again.stop(); });
  });
  loop.post([](EventLoop &l) { l.emit("data", "one"); });
  loop.run();
  // CHECK: data one

  Table table;
  table.put("a", 4);
  table.put("b", 5);
  const bool removed = table.removeFirst(5);
  std::cout << removed << ' ' << table.size() << '\n';
  // CHECK: 1 2

  const auto account = std::make_shared<weavec::cell<Account>>();
  change(account);
  std::cout << account->read()->owner << account->read()->log.size() << '\n';
  // CHECK: y1

  const auto root = std::make_shared<Node>("root");
  const auto leaf = std::make_shared<Node>("leaf");
  root->add(leaf);
  std::cout << leaf->path() << '\n';
  // CHECK: root/leaf

  Doc first("some words here");
  const Doc doc = std::move(first);
  std::cout << doc.word(1) << '\n';
  // CHECK: words
  Grid grid{.cells = std::vector<int>(6), .width = 3};
  grid.row(1)[2] = 7;
  std::cout << grid.cells[5] << '\n';
  // CHECK: 7
  Names names;
  names.add("x");
  names.add("y");
  std::cout << names.index.find(std::string_view("y"))->second << '\n';
  // CHECK: 1
}
