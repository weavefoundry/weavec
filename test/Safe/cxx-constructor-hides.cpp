// RFC 0053 amendment 119: a constructor that puts a borrow of what it is given
// where neither the class nor the parameter shows it says so.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
struct Options {
  std::vector<std::string> roots;
};
class Surface {
public:
  virtual ~Surface() = default;
  virtual void draw() = 0;
};
class Text : public Surface {
public:
  explicit Text(Options &o) : o_(o) {}
  void draw() override { std::printf("%zu\n", o_.roots.size()); }

private:
  Options &o_;
};
class Blank : public Surface {
public:
  explicit Blank(const Options &o) : n_(o.roots.size()) {}
  void draw() override { std::printf("%zu\n", n_); }

private:
  std::size_t n_;
};

class Initialized {
public:
  explicit Initialized(Options &options)
      : surface_(std::make_unique<Text>(options)) {} // expected-error {{'surface_' would keep a borrow of the parameter 'options', which the type of the object does not show [weavec-safe:escape]}}

private:
  std::unique_ptr<Surface> surface_;
};
class Assigned {
public:
  explicit Assigned(Options &options) {
    surface_ = std::make_unique<Text>(options); // expected-error {{would keep a borrow of the parameter 'options', which the type of the object does not show [weavec-safe:escape]}}
  }

private:
  std::unique_ptr<Surface> surface_;
};

// Marked, its callers see it.
class Marked {
public:
  explicit Marked(Options &options WEAVEC_LIFETIMEBOUND)
      : surface_(std::make_unique<Text>(options)) {}
  void draw() { surface_->draw(); }

private:
  std::unique_ptr<Surface> surface_;
};
Marked dangles() {
  Options options;
  return Marked(options); // expected-error {{[weavec-safe:escape]}}
}
void fine() {
  Options options;
  Marked marked(options);
  marked.draw();
}

// A member that shows it, or an object that keeps none.
class Shown {
public:
  explicit Shown(Options &options)
      : options_(options), surface_(std::make_unique<Text>(options)) {}

private:
  Options &options_;
  std::unique_ptr<Surface> surface_;
};
class Copies {
public:
  explicit Copies(std::unique_ptr<Surface> surface)
      : surface_(std::move(surface)) {}

private:
  std::unique_ptr<Surface> surface_;
};
Shown shown_dangles() {
  Options options;
  return Shown(options); // expected-error {{[weavec-safe:escape]}}
}
class Counted {
public:
  explicit Counted(const Options &options)
      : surface_(std::make_unique<Blank>(options)) {}

private:
  std::unique_ptr<Surface> surface_;
};
Counted counted() {
  Options options;
  return Counted(options);
}
class Look : public Surface {
public:
  explicit Look(const Options &o) : o_(o) {}
  void draw() override { std::printf("%zu\n", o_.roots.size()); }

private:
  const Options &o_;
};
class Reads {
public:
  explicit Reads(const Options &options)
      : surface_(std::make_unique<Look>(options)) {} // expected-error {{'surface_' would keep a borrow of the parameter 'options', which the type of the object does not show [weavec-safe:escape]}}

private:
  std::unique_ptr<Surface> surface_;
};
