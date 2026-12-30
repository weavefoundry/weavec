// RFC 0049 (amendments 24 to 26): what the rules reject by design says what
// to write instead for this code: a callback that captures what keeps it, a
// piece of an object given to its own member function, a change through a
// `std::shared_ptr`, and a view kept beside what it points into. The forms
// they name are in cxx-accepted-forms-used.cpp.
// RUN: not %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -fno-caret-diagnostics -w -ferror-limit=0 %s 2>&1 | FileCheck %s --implicit-check-not=error:
#include <weavec.h>

#include <functional>
#include <map>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class EventLoop {
public:
  // (Their bodies are in another file: RFC 0053, amendment 186.)
  void post(std::function<void()> f);
  void on(const std::string &e, std::function<void(const std::string &)> f);
  template <class F>
  void each(F &&f) {
    for (int i = 0; i < left; ++i)
      f(i);
    left = 0;
  }
  void stop() { left = 0; }
  void drop() { ready.clear(); }

private:
  std::vector<std::function<void()>> ready;
  std::map<std::string, std::vector<std::function<void(const std::string &)>>>
      handlers;
  int left = 3;
};
void callbacks() {
  EventLoop loop;
  // CHECK: error: '[&] { loop.stop(); }' points into 'loop', which 'post' may change [weavec-safe:call-alias]
  // CHECK-NEXT: note: give the callback a parameter 'EventLoop &' in place of the capture: 'post' takes a 'std::function<void(EventLoop &)>', and 'EventLoop' calls it with '*this'
  loop.post([&] { loop.stop(); });
  // CHECK: error: {{.*}} points into 'loop', which 'on' may change [weavec-safe:call-alias]
  // CHECK-NEXT: note: give the callback a parameter 'EventLoop &' in place of the capture: 'on' takes a 'std::function<void(EventLoop &, const std::string &)>', and 'EventLoop' calls it with '*this'
  loop.on("data", [&loop](const std::string &) { loop.stop(); });
  // CHECK: error: the lambda may change 'loop', which is passed with it [weavec-safe:call-alias]
  // CHECK-NEXT: note: collect the changes in a local and apply them after the call; or give the callback a parameter 'EventLoop &' in place of the capture, and let 'each' call it with '*this'
  loop.each([&](int) { loop.drop(); });
  loop.each([&](int) { loop.stop(); });
}
class App {
  EventLoop loop;
  int count = 0;

public:
  void start() {
    // CHECK: error: the lambda is kept by what 'post' keeps and captures 'this' [weavec-safe:escape]
    // CHECK-NEXT: note: a kept callable owns what it uses: capture by value what the body needs, a 'std::shared_ptr' or 'std::weak_ptr' to the object, or take the object as the callable's argument ('App &')
    loop.post([this] { ++count; });
  }
};

struct Rec {
  std::string name;
  int n = 0;
};
class Table {
  std::unordered_map<std::string, Rec> byKey;
  std::vector<Rec> all;
  int last = 0;
  void remove(std::unordered_map<std::string, Rec>::iterator it) {
    byKey.clear();
    last = it->second.n;
  }
  void drop(std::vector<Rec>::iterator it) {
    all.clear();
    last = it->n;
  }
  void touch(Rec &r) {
    all.push_back(r);
    byKey.erase("");
    ++r.n;
  }
  void add(const Rec &r) {
    byKey.erase("");
    all.push_back(r);
  }
  void addName(std::string_view s) {
    all.clear();
    all.push_back(Rec{std::string(s)});
  }

public:
  bool removeKey(const std::string &k) {
    auto it = byKey.find(k);
    if (it == byKey.end())
      return false;
    // CHECK: error: 'it' points into 'this object', which 'remove' may change through 'this' [weavec-safe:call-alias]
    // CHECK-NEXT: note: pass the element's key in place of the iterator ('const std::string key = it->first;', a copy), and let 'remove' find it again
    remove(it);
    return true;
  }
  void dropFirst() {
    // CHECK: error: 'this->all.begin()' points into 'this object', which 'drop' may change through 'this' [weavec-safe:call-alias]
    // CHECK-NEXT: note: pass the element's index in place of the iterator, and let 'drop' find it again
    drop(all.begin());
  }
  void touchKey(const std::string &k) {
    // CHECK: error: 'this->byKey[k]' points into 'this object', which 'touch' may change through 'this' [weavec-safe:call-alias]
    // CHECK-NEXT: note: leave out 'this->byKey[k]', and let 'touch' find it again (by its key or its index, if it is an element); or let 'touch' take only what it changes, not all of 'this'
    touch(byKey[k]);
    // CHECK: error: 'this->byKey[k]' points into 'this object', which 'add' may change through 'this' [weavec-safe:call-alias]
    // CHECK-NEXT: note: fix (likely): pass a copy, 'Rec(byKey[k])'
    add(byKey[k]);
    // CHECK: error: 'this->all[0].name' points into 'this object', which 'addName' may change through 'this' [weavec-safe:call-alias]
    // CHECK-NEXT: note: fix (likely): pass a copy, 'std::string(all[0].name)'
    addName(all[0].name);
  }
};

struct Account {
  std::string owner;
  std::vector<std::string> log;
  void add(std::string s) { log.push_back(std::move(s)); }
};
void change(const std::shared_ptr<Account> &a) {
  // CHECK: error: 'a' is reached through a 'std::shared_ptr', and 'add' may change what it owns [weavec-safe:owner-path]
  // CHECK-NEXT: note: share it as a 'std::shared_ptr<weavec::cell<Account>>' (weavec/cell.h): 'a->write()->add(...)' changes it and 'a->read()' reads it, which is checked when it runs; or replace the whole object
  a->add("x");
  // CHECK: error: 'a->owner' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]
  // CHECK-NEXT: note: share it as a 'std::shared_ptr<weavec::cell<Account>>' (weavec/cell.h): 'a->write()->owner' changes it and 'a->read()' reads it, which is checked when it runs; or replace the whole object
  a->owner = "y";
}
int logged() {
  // CHECK: error: '*log' is reached through a 'std::shared_ptr', and 'operator<<' may change what it owns [weavec-safe:owner-path]
  // CHECK-NEXT: note: fix (likely): share a 'weavec::cell<std::ostringstream>' (weavec/cell.h) in 'log': 'log->write()' changes it and 'log->read()' reads it, which is checked when it runs
  auto log = std::make_shared<std::ostringstream>();
  const std::function<void(int)> note = [log](int n) { *log << n; };
  note(1);
  return static_cast<int>(log->str().size());
}
class Node : public std::enable_shared_from_this<Node> {
  std::weak_ptr<Node> parent;
  std::vector<std::shared_ptr<Node>> children;

public:
  void add(std::shared_ptr<Node> child) {
    // CHECK: error: 'child->parent' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]
    // CHECK-NEXT: note: make the member 'parent' a 'weavec::cell<std::weak_ptr<Node>>' (weavec/cell.h), and change it with 'child->parent.set(...)' or through '.write()', which checks when it runs
    child->parent = weak_from_this();
    children.push_back(std::move(child));
  }
};
void grow(const std::shared_ptr<Node> &root) {
  // CHECK: error: 'root' is reached through a 'std::shared_ptr', and 'add' may change what it owns [weavec-safe:owner-path]
  // CHECK-NEXT: note: make the members of 'Node' that 'add' changes 'weavec::cell's (weavec/cell.h), which a 'const' function changes through 'write()', and 'add' 'const'
  root->add(std::make_shared<Node>());
}

class Doc {
  std::string text;
  std::vector<std::string_view> words;

public:
  Doc() = default;
  Doc(Doc &&) = default;
  void parse() {
    // CHECK: error: 'this->words' would point into 'text', a part of the same object [weavec-safe:escape]
    // CHECK-NEXT: note: an object that points into itself breaks when it is moved: keep in 'words' where the text is ('std::size_t at, size;') and make the view when it is asked for ('std::string_view(text).substr(at, size)'), or keep a 'std::string', a copy; or, to keep the view, let nothing copy or move a 'Doc' ('Doc(const Doc &) = delete; Doc &operator=(const Doc &) = delete;')
    words.push_back(std::string_view(text).substr(0, 3));
  }
};
struct Parsed {
  std::string text;
  std::string_view first;
};
Parsed parsed(std::string s) {
  Parsed p;
  p.text = std::move(s);
  p.first = p.text;
  // CHECK: error: what is returned points into 'p.text', which does not outlive the function [weavec-safe:escape]
  // CHECK-NEXT: note: an object that points into itself breaks when it is moved: keep in 'first' where the text is ('std::size_t at, size;') and make the view when it is asked for ('std::string_view(text).substr(at, size)'), or keep a 'std::string', a copy
  return p;
}
struct Grid {
  std::vector<int> cells;
  std::vector<std::span<int>> rows;
  void cut(std::size_t n) {
    // CHECK: error: 'this->rows' would point into 'cells', a part of the same object [weavec-safe:escape]
    // CHECK-NEXT: note: an object that points into itself breaks when it is moved: keep in 'rows' a start and a size, and make the view when it is asked for ('std::span(cells).subspan(start, size)')
    rows.push_back(std::span<int>(cells).first(n));
  }
};
struct Names {
  std::vector<std::string> all;
  std::map<std::string_view, int> index;
  void add(std::string s) {
    all.push_back(std::move(s));
    // CHECK: error: 'this->index' would point into 'all', a part of the same object [weavec-safe:escape]
    // CHECK-NEXT: note: an object that points into itself breaks when it is moved: keep in 'index' a copy that owns its text ('std::string'), or the index or the key of the element of 'all'
    index[all.back()] = 1;
  }
};
