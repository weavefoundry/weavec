// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0053, amendment 118: a member function may change what its object refers
// to, `const` or not, and also where the call names the object by `this` or by
// a pointer: a borrow of that is not passed beside the object, and ends at the
// call. What an object was given as `const` it does not change.

#include <cstdio>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

struct Options {
  std::vector<std::string> roots;
  std::string name;
  int depth = 0;
};
void use(const std::string &text);

class Lister {
public:
  explicit Lister(Options &options) : options_(options) {}
  void arguments() {
    list(options_.roots);       // expected-error {{'list' may change what this object refers to, and 'this->options_.roots' is passed with it [weavec-safe:call-alias]}}
    this->list(options_.roots); // expected-error {{'list' may change what this object refers to}}
    show(options_.roots);       // expected-error {{'show' may change what this object refers to}}
    list(own_);                 // expected-error {{'this->own_' is a part of 'this object', which 'list' may change through 'this' [weavec-safe:call-alias]}}
    count(options_.depth);
    look(options_.name);
    const std::vector<std::string> copy = options_.roots;
    list(copy);
  }
  void arguments_of_const() const {
    show(options_.roots); // expected-error {{'show' may change what this object refers to}}
    look(options_.name);
  }
  void borrows() const {
    const std::string &first = options_.roots[0];
    show({});
    use(first); // expected-error {{'first' points into 'this object', which the call to 'show' may reach through its object [weavec-safe:stale-borrow]}}
  }
  void loop() const {
    for (const std::string &root : options_.roots) // expected-error {{the loop over 'this->options_.roots' continues after the call to 'empty', which may reach 'this object' [weavec-safe:stale-borrow]}}
      if (root.empty())
        empty();
  }
  void reads() const {
    const std::string &first = options_.roots[0];
    look(first);
    use(first);
  }
  void its_own() {
    const std::string &first = own_[0];
    show({});
    use(first);
  }

private:
  void list(const std::vector<std::string> &roots);
  void show(const std::vector<std::string> &roots) const;
  void count(int depth);
  void look(const std::string &text) const { std::puts(text.c_str()); }
  void empty() const { options_.roots.clear(); }
  Options &options_;
  std::vector<std::string> own_;
};

struct Peer {
  Options &options;
  void text(const std::string &text);
  void view(std::string_view text);
};
void by_pointer(Peer *peer) {
  peer->text(peer->options.name); // expected-error {{'text' may change 'peer', which is passed with 'peer->options.name' [weavec-safe:call-alias]}}
  peer->view(peer->options.name); // expected-error {{'view' may change 'peer', which is passed with 'peer->options.name' [weavec-safe:call-alias]}}
}
void by_reference(Peer &peer) {
  peer.view(peer.options.name); // expected-error {{'view' may change 'peer', which is passed with 'peer.options.name' [weavec-safe:call-alias]}}
}

// What it draws on may be made from the options, which it was given as `const`.
class Surface {
public:
  virtual ~Surface() = default;
  virtual void draw() = 0;
};
class Printer {
public:
  explicit Printer(const Options &options);
  void print(const std::vector<std::string> &roots);
  void flush();

private:
  const Options &options_;
  std::unique_ptr<Surface> surface_;
};
class Editor {
public:
  explicit Editor(Options &options WEAVEC_LIFETIMEBOUND);
  void edit(const std::vector<std::string> &roots);

private:
  std::unique_ptr<Surface> surface_;
};
void given_const(const Options &options) {
  Printer printer(options);
  printer.print(options.roots);
  const std::string &first = options.roots[0];
  printer.flush();
  use(first);
}
void given(Options &options) {
  Printer printer(options);
  printer.print(options.roots);
  Editor editor(options);
  editor.edit(options.roots); // expected-error {{'edit' may change 'options' through 'editor', which is passed with 'options.roots' [weavec-safe:call-alias]}}
}
