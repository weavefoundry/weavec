// RFC 0053 amendment 131: a callback that changes what a reference member names,
// given to a member function that does not use the member; and one that only
// writes what it reads to a stream.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <utility>
#include <vector>
class Writer {
public:
  explicit Writer(std::string &out, std::vector<int> &v) : out_(out), v_(v) {}
  void ok(const std::vector<std::string> &names) {
    list(names, [this](const std::string &name) { out_ += name; });
  }
  void bad() {
    each([this](int i) { v_.push_back(i); }); // expected-error {{the lambda may change 'v_', which is passed with it [weavec-safe:call-alias]}}
  } // each iterates v_
  void bad2() {
    eachBy([this](int i) { v_.push_back(i); }); // expected-error {{the lambda may change 'v_', which is passed with it [weavec-safe:call-alias]}}
  } // through a member
  void bad3(const std::string &s) {
    list({s}, [this](const std::string &) { v_.clear(); });
    (void)s;
  }
  void bad4() {
    listOf(out_, [this](char c) { out_ += c; }); // expected-error {{the lambda may change 'out_', which is passed with it [weavec-safe:call-alias]}}
  }

private:
  template <typename Each>
  void list(const std::vector<std::string> &names, Each &&each) {
    for (const std::string &name : names)
      each(name);
  }
  template <typename Each>
  void each(Each &&each) {
    for (int i : v_) // expected-error {{the loop over 'this->v_' continues after the call to 'operator()', which may change 'v_' through 'each' [weavec-safe:stale-borrow]}}
      each(i);
  }
  template <typename Each>
  void eachBy(Each &&f) {
    each(f);
  }
  template <typename Each>
  void listOf(const std::string &s, Each &&f) {
    for (char c : s)
      f(c);
  }
  std::string &out_;
  std::vector<int> &v_;
};
class Lines {
public:
  explicit Lines(std::ostream &out) : out_(out) {}
  void write(const std::vector<std::string> &names) {
    list(names, [this](const std::string &name) { out_ << name; });
  }

private:
  template <typename Each>
  void list(const std::vector<std::string> &names, Each &&each) {
    for (const std::string &name : names)
      each(name);
  }
  std::ostream &out_;
};
void print(std::ostream &out, const std::vector<std::string> &names) {
  Lines(out).write(names);
}
class Shell {
public:
  Shell() {
    commands_.insert_or_assign("1", [this](int) {
      for (const auto &[name, handler] : commands_)
        std::cout << name;
    });
    commands_.insert_or_assign("2", [this](int) {
      for (const auto &each : commands_)
        std::cout << each.first;
    });
    commands_.insert_or_assign("3", [this](int) {
      for (const auto &each : commands_)
        (void)each;
    });
    commands_.insert_or_assign("4",
                               [this](int) { std::cout << commands_.size(); });
    commands_.insert_or_assign("5", [this](int) {
      for (const auto &[name, handler] : std::as_const(commands_))
        std::cout << name;
    });
    commands_.insert_or_assign("6", [this](int) { // expected-error {{the lambda is kept in 'commands_' of the object it captures, and may change 'commands_' while it runs [weavec-safe:escape]}}
      for (auto &[name, handler] : commands_)
        handler = nullptr;
    });
    commands_.insert_or_assign("7", [this](int) { list(); });
    commands_.insert_or_assign("8", [this](int) { // expected-error {{the lambda is kept in 'commands_' of the object it captures, and may change 'commands_' while it runs [weavec-safe:escape]}}
      auto it = commands_.begin();
      it->second = nullptr;
    });
    commands_.insert_or_assign("9", [this](int) {
      auto it = commands_.find("1");
      if (it != commands_.end())
        std::cout << it->first;
    });
  }
  Shell(const Shell &) = delete;
  Shell &operator=(const Shell &) = delete;

private:
  void list() const {
    for (const auto &[name, handler] : commands_)
      std::cout << name;
  }
  std::map<std::string, std::function<void(int)>> commands_;
};
