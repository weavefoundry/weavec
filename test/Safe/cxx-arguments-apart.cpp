// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0053, amendment 109: what a function is given is apart. An object that
// refers to what it changes is not passed beside that, nor is an element beside
// its container or an element that may be the same one; and of two objects that
// may refer to one, the callee takes a change through either to be one of both.

#include <functional>
#include <map>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace holders {
struct Task {
  virtual ~Task() = default;
  virtual void run() = 0;
};
struct Clear final : Task {
  std::vector<int> &v;
  explicit Clear(std::vector<int> &x) : v(x) {}
  void run() override {
    v.clear();
    v.shrink_to_fit();
  }
};
int sum(Task &task, const std::vector<int> &v) {
  int s = 0;
  for (int i : v) {
    task.run();
    s += i;
  }
  return s;
}
int direct(std::vector<int> v) {
  Clear task(v);
  return sum(task, v); // expected-error {{'sum' may change 'v' through 'task', which is passed with 'v' [weavec-safe:call-alias]}}
}
int owned(std::unique_ptr<Task> task, const std::vector<int> &v);
int inPointer(std::vector<int> v) {
  return owned(std::make_unique<Clear>(v), v); // expected-error {{'owned' may change 'v' through 'std::make_unique<Clear>(v)', which is passed with 'v' [weavec-safe:call-alias]}}
}
struct Trimmer {
  std::vector<int> &rows;
  void run() { rows.pop_back(); }
};
struct Around {
  Trimmer trimmer;
};
int trim(Trimmer &trimmer, const std::vector<int> &rows);
int trimAround(const Around &around, const std::vector<int> &rows);
int trimElement(Trimmer trimmer, const std::vector<std::vector<int>> &all);
int plain(std::vector<int> &rows) {
  Trimmer trimmer{rows};
  return trim(trimmer, rows); // expected-error {{'trim' may change 'rows' through 'trimmer', which is passed with 'rows' [weavec-safe:call-alias]}}
}
int nested(std::vector<int> &rows) {
  const Around held{{rows}};
  return trimAround(held, rows); // expected-error {{'trimAround' may change 'rows' through 'held', which is passed with 'rows' [weavec-safe:call-alias]}}
}
int element(std::vector<std::vector<int>> &all) {
  return trimElement(Trimmer{all[0]}, all); // expected-error {{'trimElement' may change 'all' through 'Trimmer{all[0]}', which is passed with 'all' [weavec-safe:call-alias]}}
}
int another(std::vector<int> v, const std::vector<int> &w) {
  Clear task(v);
  return sum(task, w);
}
class Runner {
  Task &task_;
  const std::vector<int> &all_;

public:
  Runner(Task &task, const std::vector<int> &all) : task_(task), all_(all) {}
  int go() {
    int s = 0;
    for (int i : all_) {
      task_.run();
      s += i;
    }
    return s;
  }
};
int constructed(std::vector<int> v) {
  Clear task(v);
  Runner runner(task, v); // expected-error {{'Runner' may change 'v' through 'task', which is passed with 'v' [weavec-safe:call-alias]}}
  return runner.go();
}
struct Both {
  Task &task;
  const std::vector<int> &all;
};
int both(Both b);
int braced(std::vector<int> v) {
  Clear task(v);
  return both({task, v}); // expected-error {{'v' is what, or a part of what, 'Both' may change through its member 'task' [weavec-safe:call-alias]}}
}
struct Calls {
  std::function<void()> call;
  const std::vector<int> &all;
};
int calls(const Calls &c);
int callable(std::vector<int> v) {
  return calls(Calls{[&] { v.clear(); }, v}); // expected-error {{the lambda is kept by 'call' and captures 'v' by reference [weavec-safe:escape]}} expected-error {{'v' is what, or a part of what, 'Calls' may change through its member 'call' [weavec-safe:call-alias]}}
}
// Two objects may write to one stream, count in one integer, or refer to one
// object that owns something, which the callee knows.
struct Log {
  std::ostream &out;
  void line(std::string_view text);
};
struct Count {
  int &n;
};
void logs(Log &a, Log &b);
void logTo(Log &a, std::ostream &out);
void counts(Count a, Count b);
void shared(std::ostream &out, int n) {
  Log a{out}, b{out};
  logs(a, b);
  logTo(a, out);
  Count c{n};
  counts(c, c);
}
} // namespace holders

namespace callee {
struct Errors {
  std::vector<std::string> items;
  void add(std::string text) { items.push_back(std::move(text)); }
};
struct Parser {
  Errors &errors;
  int at = 0;
};
struct Checker {
  Errors &errors;
  void check(int n);
};
int loop(Parser &p, Checker &c) {
  int s = 0;
  for (const std::string &each : p.errors.items) { // expected-error {{the loop over 'p.errors.items' continues after the call to 'check', which may change 'p.errors' through 'c' [weavec-safe:stale-borrow]}}
    c.check(s);
    s += static_cast<int>(each.size()); // expected-error {{'each' points into 'p.errors', which the call to 'check' may change through 'c' [weavec-safe:stale-borrow]}}
  }
  return s;
}
int member(Parser &p, Checker &c) {
  const std::string &first = p.errors.items[0];
  c.errors.items.clear();
  return static_cast<int>(first.size()); // expected-error {{'first' points into 'p.errors', which the call to 'clear' may change through 'c.errors' [weavec-safe:stale-borrow]}}
}
int copied(Parser &p, Checker &c) {
  const std::string first = p.errors.items[0];
  c.check(1);
  ++p.at;
  c.check(p.at);
  return static_cast<int>(first.size() + p.errors.items.size());
}
class Compiler {
  Parser &parser_;
  Checker &checker_;

public:
  Compiler(Parser &p, Checker &c) : parser_(p), checker_(c) {}
  int run() { return copied(parser_, checker_) + loop(parser_, checker_); }
};
struct Held {
  Parser parser;
  Checker checker;
  int run() {
    int s = 0;
    for (const std::string &each : parser.errors.items) { // expected-error {{the loop over 'this->parser.errors.items' continues after the call to 'check', which may change 'errors' through 'checker' [weavec-safe:stale-borrow]}}
      checker.check(s);
      s += static_cast<int>(each.size()); // expected-error {{'each' points into 'errors', which the call to 'check' may change through 'checker' [weavec-safe:stale-borrow]}}
    }
    return s;
  }
  int count() {
    checker.check(1);
    return parser.at++;
  }
};
class Direct {
  Parser &parser_;
  Checker &checker_;

public:
  Direct(Parser &p, Checker &c) : parser_(p), checker_(c) {}
  int run() {
    const std::string &first = parser_.errors.items[0];
    checker_.check(1);
    return static_cast<int>(first.size()); // expected-error {{'first' points into 'errors', which the call to 'check' may change through 'checker_' [weavec-safe:stale-borrow]}}
  }
};
int made() {
  Errors errors;
  Parser p{errors};
  Checker c{errors};
  return copied(p, c) + Compiler(p, c).run();
}
int beside(Parser &p, Errors &e);
int given() {
  Errors errors;
  Parser p{errors};
  return beside(p, errors); // expected-error {{'beside' may change 'errors' through 'p', which is passed with 'errors' [weavec-safe:call-alias]}}
}
// What the two have in common owns no text; or something else does.
struct Lexer {
  const std::string &text;
  Errors &errors;
  std::string_view word();
};
int lexed(Lexer &l, Checker &c) {
  const std::string_view word = l.word();
  c.check(1);
  return static_cast<int>(word.size());
}
struct Names {
  const std::string &text;
  std::vector<int> &ends;
  std::string_view next();
};
struct Ends {
  std::vector<int> &ends;
  void add(int n);
};
int names(Names &n, Ends &e) {
  const std::string_view word = n.next();
  e.add(1);
  return static_cast<int>(word.size());
}
} // namespace callee

namespace elements {
using Texts = std::vector<std::string>;
void join(std::string &to, const std::string &from) {
  for (char c : from)
    to.push_back(c);
}
void any(Texts &v, int i, int j) { join(v[i], v[j]); } // expected-error {{'v[i]', which 'join' may change, may be 'v[j]' [weavec-safe:call-alias]}}
void other(Texts &v, int i) {
  join(v[i], v[i + 1]);
  join(v[0], v[1]);
  join(v.at(0), v.at(1));
  std::swap(v[0], v[i]);
}
void locals(Texts &v, int i, int j) {
  std::string &a = v[i];
  const std::string &b = v[j];
  join(a, b); // expected-error {{'a', which 'join' may change, may be 'b' [weavec-safe:call-alias]}}
}
void copies(Texts &v, int i, int j) { join(v[i], std::string(v[j])); }
struct Pair {
  std::string name, value;
  std::vector<int> all;
};
void members(std::vector<Pair> &v, int i, int j) {
  join(v[i].name, v[j].value);
  join(v[i].name, v[j].name); // expected-error {{'v[i].name', which 'join' may change, may be 'v[j].name' [weavec-safe:call-alias]}}
}
void part(std::vector<int> &all, const Pair &pair);
void inside(std::vector<Pair> &v, int i, int j) { part(v[i].all, v[j]); } // expected-error {{'v[i].all', which 'part' may change, may be 'v[j]' [weavec-safe:call-alias]}}
void keys(std::map<int, std::string> &m, int i, int j) {
  join(m[1], m[2]);
  join(m[i], m[j]); // expected-error {{'m[i]', which 'join' may change, may be 'm[j]' [weavec-safe:call-alias]}}
}
void fill(std::string &one, const Texts &all);
void container(Texts &v) { fill(v[0], v); } // expected-error {{'v[0]', which 'fill' may change, is a part of 'v' [weavec-safe:call-alias]}}
struct Node {
  std::vector<Node> kids;
  std::string name;
  void add(const Node &root);
};
void nodes(Node &root) { root.kids[0].add(root); } // expected-error {{'root.kids[0]', which 'add' may change, is a part of 'root' [weavec-safe:call-alias]}}
struct Point {
  int x = 0;
};
void move(Point &p, const std::vector<Point> &all);
void values(std::vector<Point> &v, int i) { move(v[i], v); }
class Table {
  Texts all_;
  void clear(std::string &one) { one.clear(); }

public:
  void first() { clear(all_[0]); }
};
} // namespace elements

// Amendment 110: what an object holds as a view that writes nothing, no call
// changes through it.
struct Environment {
  virtual ~Environment() = default;
  virtual std::string lookup(std::string_view name) const = 0;
};
class Scope : public Environment {
public:
  Scope() = default;
  explicit Scope(std::string &log WEAVEC_LIFETIMEBOUND); // expected-error {{expected ')'}}
  std::string lookup(std::string_view name) const override;
  void load(std::string_view path);

private:
  std::vector<std::string_view> paths_;
};
struct Settings {
  std::string manifest;
};
int run(const Settings &settings, Scope &scope);

int only_read(std::string manifest) {
  Settings settings{std::move(manifest)};
  Scope scope;
  scope.load(settings.manifest);
  return run(settings, scope);
}
int written(std::string manifest) {
  Settings settings{std::move(manifest)};
  Scope scope(settings.manifest);
  return run(settings, scope); // expected-error {{'run' may change 'settings.manifest' through 'scope', which is passed with 'settings' [weavec-safe:call-alias]}}
}
