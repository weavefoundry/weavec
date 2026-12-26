// RFC 0052 §5.1, RFC 0053, amendment 74: what a lambda's body changes through a
// name it gives a part of 'this' or of a capture: a reference, a pointer, an
// iterator, a choice of two, what a member function or a lambda returns.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <string>
#include <string_view>
#include <vector>
void use(std::string_view);
struct Text {
  std::vector<std::string> lines, other;
  std::vector<std::string_view> names;
  void clear() { lines.clear(); }
  std::vector<std::string> &all() { return lines; }

  void object() {
    auto &line = lines.front();
    auto f = [this] {
      Text &self = *this;
      self.clear();
    };
    f();
    use(line); // expected-error {{'line' was taken from 'this object' before the call of 'f', which changes 'this object' [weavec-safe:stale-borrow]}}
  }
  void pointer() {
    auto &line = lines.front();
    auto f = [this] {
      Text *self = this;
      self->lines.clear();
    };
    f();
    use(line); // expected-error {{'line' was taken from 'lines' before the call of 'f', which changes 'lines' [weavec-safe:stale-borrow]}}
  }
  void assignedLater() {
    auto &line = lines.front();
    auto f = [this] {
      Text *self;
      self = this;
      self->lines.clear();
    };
    f();
    use(line); // expected-error {{'line' was taken from 'this object' before the call of 'f', which changes 'this object' [weavec-safe:stale-borrow]}}
  }
  void member() {
    auto &line = lines.front();
    auto f = [this] {
      auto &all = lines;
      all.clear();
    };
    f();
    use(line); // expected-error {{'line' was taken from 'lines' before the call of 'f', which changes 'lines' [weavec-safe:stale-borrow]}}
  }
  void nested() {
    auto &line = lines.front();
    auto f = [this] {
      auto &all = lines;
      [&] { all.clear(); }();
    };
    f();
    use(line); // expected-error {{'line' was taken from 'lines' before the call of 'f', which changes 'lines' [weavec-safe:stale-borrow]}}
  }
  void initCapture() {
    auto &line = lines.front();
    auto f = [this] { [all = &lines] { all->clear(); }(); };
    f();
    use(line); // expected-error {{'line' was taken from 'lines' before the call of 'f', which changes 'lines' [weavec-safe:stale-borrow]}}
  }
  void returnedByLambda() {
    auto &line = lines.front();
    auto f = [this] {
      auto get = [this]() -> std::vector<std::string> & { return lines; };
      get().clear();
    };
    f();
    use(line); // expected-error {{'line' was taken from 'lines' before the call of 'f', which changes 'lines' [weavec-safe:stale-borrow]}}
  }
  void returnedByMember() {
    auto &line = lines.front();
    auto f = [this] {
      auto &all = this->all();
      all.clear();
    };
    f();
    use(line); // expected-error {{'line' was taken from 'lines' before the call of 'f', which changes 'lines' [weavec-safe:stale-borrow]}}
  }
  void choice(bool first) {
    auto &line = lines.front();
    auto f = [this, first] { (first ? lines : other).clear(); };
    f();
    use(line); // expected-error {{'line' was taken from 'lines' before the call of 'f', which changes 'lines' [weavec-safe:stale-borrow]}}
  }
  void elements() {
    std::string_view line = lines.front();
    auto f = [this] {
      for (auto &each : lines)
        each.clear();
    };
    f();
    use(line); // expected-error {{'line' was taken from 'lines' before the call of 'f', which changes 'lines' [weavec-safe:stale-borrow]}}
  }

  // Another member, a copy, and what is only read.
  void otherMember() {
    auto &line = other.front();
    auto f = [this] {
      auto &all = this->all();
      all.clear();
    };
    f();
    use(line);
  }
  void copy() {
    auto &name = names.front();
    auto f = [this] {
      auto kept = names;
      kept.clear();
    };
    f();
    use(name);
  }
  void reads() {
    auto &line = lines.front();
    auto f = [this] {
      const auto &all = lines;
      use(all[0]);
      for (auto &each : lines)
        use(each);
    };
    f();
    use(line);
  }
};
