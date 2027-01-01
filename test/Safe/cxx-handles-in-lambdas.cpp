// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0068, amendment 14, and RFC 0053, amendment 267: what a lambda captured
// that only names objects stays good when they change.

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
#include <weavec/cell.h>
namespace copied {
class WEAVEC_ALIASED Ui;
struct Signal {
  using Fn = std::function<void(Ui &)>;
  std::shared_ptr<weavec::cell<std::vector<std::shared_ptr<const Fn>>>> slots;
  void connect(Fn fn) const {
    slots->write()->push_back(std::make_shared<const Fn>(std::move(fn)));
  }
};
struct Number {
  std::shared_ptr<weavec::cell<int>> value;
  Signal changed;
  void set(int to) const;
};
class WEAVEC_ALIASED Button {
public:
  virtual ~Button() = default;
  Signal clicked;
};
class WEAVEC_ALIASED Ui {
public:
  Button *find();
  Button *other() const;
  std::vector<std::unique_ptr<Button>> buttons_;
};
void a(Ui &ui, const Number &number) {
  auto add = [number](Ui &) { number.set(1); };
  Button *const b = ui.find();
  b->clicked.connect(add);
}
void b(Ui &ui, const Number &number) {
  auto add = [number](Ui &) { number.set(1); };
  Button *const b = ui.other();
  b->clicked.connect(add);
}
void c(Button *b, const Number &number) {
  auto add = [number](Ui &) { number.set(1); };
  b->clicked.connect(add);
}
void d(Ui &ui, const Number &number) {
  Button *const b = ui.find();
  auto add = [number](Ui &) { number.set(1); };
  b->clicked.connect(add);
}
void e(Ui &ui, const Number &number) {
  auto add = [number](Ui &) { number.set(1); };
  Button *const b = ui.find();
  b->clicked.connect([add](Ui &u) { add(u); });
}
void f(Ui &ui, int &k) {
  auto add = [&k](Ui &) { ++k; };
  Button *const b = ui.find();
  // expected-error@+1 {{'add' is kept by what 'connect' keeps and captures 'k' by reference [weavec-safe:escape]}}
  b->clicked.connect(add);
}
void g(Ui &ui) {
  int k = 0;
  auto add = [k](Ui &) mutable { ++k; };
  Button *const b = ui.find();
  b->clicked.connect(add);
}
void h(Ui &ui, std::shared_ptr<int> p) {
  auto add = [p](Ui &) { ++*p; };
  Button *const b = ui.find();
  b->clicked.connect(add);
}
void i(Ui &ui, const Number &number) {
  auto add = [number](Ui &) { number.set(1); };
  Button *const b = ui.find();
  b->clicked.connect(std::move(add));
}
void j(Ui &ui, const Number &number) {
  Signal::Fn add = [number](Ui &) { number.set(1); };
  Button *const b = ui.find();
  b->clicked.connect(add);
}
} // namespace copied
namespace given {
class WEAVEC_ALIASED Field {
public:
  virtual ~Field() = default;
  std::string content() const;
  std::string edit();
  Field *parent_ = nullptr;
  std::string own;
};
class Plain {
public:
  std::string content() const;
  std::string edit();
  std::string own;
};
using Slot = std::function<void(const std::string &)>;
struct Text {
  std::shared_ptr<weavec::cell<std::string>> value;
  std::shared_ptr<weavec::cell<std::vector<Slot>>> slots;
  void set(std::string to) const { value->set(to); }
};
struct Only {
  std::shared_ptr<weavec::cell<std::string>> value;
  void set(std::string to) const { value->set(to); }
};
struct Str {
  std::string value;
  void set(std::string to) const;
};
void a(const Text &text, Field &given) {
  auto copy = [text](Field &field) { text.set(field.content()); };
  copy(given);
}
void b(const Text &text, Plain &given) {
  auto copy = [text](Plain &field) { text.set(field.content()); };
  copy(given);
}
void c(const Only &text, Field &given) {
  auto copy = [text](Field &field) { text.set(field.content()); };
  copy(given);
}
void d(const Str &text, Field &given) {
  auto copy = [text](Field &field) { text.set(field.content()); };
  copy(given);
}
void e(const Text &text, Field &given) {
  auto copy = [text](Field &field) { text.set(field.edit()); };
  copy(given);
}
void f(const Text &text, Field &given) {
  auto copy = [&text](Field &field) { text.set(field.content()); };
  copy(given);
}
void g(const Text &text, Field &field) {
  auto copy = [text, &field] { text.set(field.content()); };
  copy();
}
void h(const Text &text, Plain &given) {
  auto copy = [text](Plain &field) { text.set(field.edit()); };
  copy(given);
}
void i(const Text &text, Field &field) {
  const Text mine = text;
  mine.set(field.content());
}
void j(Field &field) {
  Text mine;
  mine.set(field.content());
}
} // namespace given
namespace events {
class WEAVEC_ALIASED Ui {
public:
  std::string name;
  void rename();
  std::string title() const;
};
struct Event {
  Ui &ui;
  float y = 0;
};
struct Ctx {
  Ui *ui;
  std::string_view word;
  int k = 0;
};
class WEAVEC_ALIASED View {
public:
  float extent() const;
  void rename();
  bool on_bar(float y) const { return y < extent(); }
  void a(Event &event) {
    auto follow = [&] { offset_ = event.y; };
    if (on_bar(event.y))
      follow();
  }
  void b(Event &event) {
    auto follow = [&] { offset_ = event.y; };
    rename();
    follow();
  }
  void c(Event &event) {
    auto follow = [&] { offset_ = event.ui.name.size(); };
    rename();
    follow();
  }
  void d(Event &event) {
    const std::string &n = event.ui.name;
    auto follow = [&] { offset_ = n.size(); };
    event.ui.rename();
    follow();
  }
  void e(Ctx ctx) {
    auto follow = [&] { offset_ = ctx.word.size(); };
    ctx.ui->rename();
    follow();
  }
  void f(Event &event) {
    auto follow = [&, v = std::string_view(event.ui.name)] {
      offset_ = event.y + v.size();
    };
    event.ui.rename();
    // expected-error@+1 {{'follow' points into 'event.ui', which 'rename' may have changed [weavec-safe:stale-borrow]}}
    follow();
  }
  void g(Event &event) {
    Ui &u = event.ui;
    auto follow = [&] { offset_ = event.y + u.name.size(); };
    event.ui.rename();
    follow();
  }

private:
  float offset_ = 0;
  Ui *ui_ = nullptr;
};
void h(Ui &ui) {
  Ctx c{&ui, ui.name};
  auto f = [&] { return c.word.size(); };
  ui.name = "x";
  // expected-error@+1 {{'f' points into 'ui.name', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  (void)f();
}
void i(std::string &s) {
  Ctx c{nullptr, s};
  auto f = [&] { return c.word.size(); };
  s = "x";
  // expected-error@+1 {{'f' points into 's', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  (void)f();
}
void j(std::string &s) {
  Ctx c{nullptr, s};
  auto f = [&] { return c.k; };
  s = "x";
  // expected-error@+1 {{'f' points into 's', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  (void)f();
}
void k(Ctx &c, std::string &s) {
  // expected-error@+1 {{'c.word' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
  c.word = s;
  auto f = [&] { return c.word.size(); };
  // expected-error@+1 {{'c.word' keeps a borrow of 's', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  s = "x";
  (void)f();
}
void use(Ctx &c);
void l(Ctx &c) {
  auto f = [&] { return c.word.size(); };
  use(c);
  (void)f();
}
} // namespace events
namespace spans {
struct Item {
  float base = 0;
  std::string s;
};
struct Line {
  std::span<Item> items;
};
struct Own {
  std::vector<Item> items;
};
void a(Line &line, float gaps) {
  auto sum = [&] {
    float used = gaps;
    for (const Item &item : line.items)
      used += item.base;
    return used;
  };
  const float first = sum();
  (void)first;
  (void)sum();
}
void b(Line &line, float gaps) {
  auto sum = [&] {
    float used = gaps;
    used += line.items[0].base;
    return used;
  };
  const float first = sum();
  (void)first;
  (void)sum();
}
void c(Line &line, float gaps) {
  auto sum = [&] { return gaps + line.items[0].base; };
  const float first = sum();
  (void)first;
  (void)sum();
}
void d(Own &line, float gaps) {
  auto sum = [&] {
    float used = gaps;
    for (const Item &item : line.items)
      used += item.base;
    return used;
  };
  const float first = sum();
  (void)first;
  (void)sum();
}
void e(Line &line, float gaps) {
  auto sum = [&] {
    float used = gaps;
    for (Item &item : line.items)
      item.base += used;
    return used;
  };
  const float first = sum();
  (void)first;
  (void)sum();
}
void f(Line &line, float gaps) {
  auto sum = [&] {
    float used = gaps;
    for (Item &item : line.items)
      item.s += "x";
    return used;
  };
  std::string_view v = line.items[0].s;
  (void)sum();
  // expected-error@+1 {{'v' was taken from 'line' before the call of 'sum', which changes 'line' [weavec-safe:stale-borrow]}}
  (void)v.size();
}
void g(Line &line, float gaps) {
  auto sum = [&] {
    float used = gaps;
    for (const Item &item : line.items)
      used += item.base;
    return used;
  };
  std::string_view v = line.items[0].s;
  (void)sum();
  // expected-error@+1 {{'v' was taken from 'line' before the call of 'sum', which changes 'line' [weavec-safe:stale-borrow]}}
  (void)v.size();
}
void h(Line &line, const std::string &gaps) {
  auto sum = [&] {
    float used = float(gaps.size());
    for (const Item &item : line.items)
      used += item.base;
    return used;
  };
  (void)sum();
  (void)sum();
}
void i(Line &line, std::string gaps) {
  auto sum = [&, v = std::string_view(gaps)] {
    gaps += "x";
    // expected-error@+1 {{'v' points into 'gaps', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
    return line.items[0].base + v.size();
  };
  (void)sum();
}
void j(Line &line, std::vector<int> gaps) {
  auto sum = [&, v = &gaps[0]] {
    gaps.push_back(1);
    // expected-error@+1 {{'v' points into 'gaps', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
    return line.items[0].base + *v;
  };
  (void)sum();
  // expected-error@+1 {{'sum' was taken from 'gaps' before the call of 'sum', which changes 'gaps' [weavec-safe:stale-borrow]}}
  (void)sum();
}
void k(Line &line, std::string &gaps) {
  auto sum = [&, v = std::string_view(line.items[0].s)] {
    line.items[0].s += "x";
    // expected-error@+1 {{'v' points into 'line.items', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
    return gaps.size() + v.size();
  };
  (void)sum();
  // expected-error@+1 {{'sum' was taken from 'line' before the call of 'sum', which changes 'line' [weavec-safe:stale-borrow]}}
  (void)sum();
}
} // namespace spans
namespace named {
class WEAVEC_ALIASED Ui;
struct Event {
  Ui &ui;
  float y = 0;
};
struct Word {
  Ui &ui;
  std::string_view text;
};
class WEAVEC_ALIASED View {
public:
  bool on_bar(float y) const;
  void rename();
  std::string name;
  void a(Event &event) {
    auto f = [&] { offset_ = event.y; };
    if (on_bar(event.y))
      f();
  }
  void b(Event &event) {
    auto f = [&] { offset_ = event.y; };
    rename();
    f();
  }
  void c(Event event) {
    auto f = [&] { offset_ = event.y; };
    rename();
    f();
  }
  void d(Event event) {
    auto f = [this, event] { offset_ = event.y; };
    rename();
    f();
  }
  void e(Word &event) {
    auto f = [&] { offset_ = event.text.size(); };
    rename();
    // expected-error@+1 {{'f' points into 'event', which the call to 'rename' may change through 'this object' [weavec-safe:stale-borrow]}}
    f();
  }
  void g(Event &event) {
    auto f = [&, v = std::string_view(name)] { offset_ = event.y + v.size(); };
    rename();
    // expected-error@+1 {{'f' points into 'this object', which 'rename' may have changed [weavec-safe:stale-borrow]}}
    f();
  }
  void h(Event &event, const std::string &s) {
    auto f = [&, v = s.data()] { offset_ = event.y + *v; };
    rename();
    f();
  }
  void i(Event &event) {
    const std::string &n = name;
    auto f = [&] { offset_ = event.y + n.size(); };
    rename();
    // expected-error@+1 {{'f' points into 'event', which the call to 'rename' may change through 'this object' [weavec-safe:stale-borrow]}}
    f();
  }
  void j(Event &event, View &o) {
    const char &n = o.name[0];
    auto f = [&] { offset_ = event.y + n; };
    rename();
    // expected-error@+1 {{'f' points into what an object of a WEAVEC_ALIASED class owns, which 'rename' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
    f();
  }

private:
  float offset_ = 0;
  Ui *ui_ = nullptr;
};
struct Ev {
  Ui &ui;
  float y = 0;
};
class WEAVEC_ALIASED W2 {
public:
  void rename();
  void a() {
    Ev &e = list[0];
    auto f = [&] { offset_ = e.y; };
    rename();
    // expected-error@+1 {{'f' points into 'this object', which 'rename' may have changed [weavec-safe:stale-borrow]}}
    f();
  }
  void b(std::vector<Ev> &l) {
    Ev &e = l[0];
    auto f = [&] { offset_ = e.y; };
    l.clear();
    // expected-error@+1 {{'f' points into 'l', which 'clear' may have changed [weavec-safe:stale-borrow]}}
    f();
  }
  std::vector<Ev> list;
  float offset_ = 0;
};
} // namespace named
namespace texts {
class WEAVEC_ALIASED View {
public:
  void rename();
  std::string name;
  void h(const std::string &s) {
    auto v = s.data();
    rename();
    offset_ += *v;
  }
  void k(const std::string &s) {
    auto f = [&, v = s.data()] { offset_ = *v; };
    rename();
    f();
  }
  // expected-error@+1 {{'this->name' is a part of 'this object', which 'h' may change through 'this' [weavec-safe:call-alias]}}
  void m() { h(name); }
  void n(View &o) { o.h(name); }
  // expected-error@+1 {{'o.name' is a part of 'o', which 'h' may change [weavec-safe:call-alias]}}
  void p(View &o) { o.h(o.name); }
  float offset_ = 0;
};
} // namespace texts
