// RFC 0046 amendment 27: what a pointer to a class with virtual functions names
// is safe to share if every class the unit derives from it is.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>
struct Shape {
  virtual ~Shape() = default;
  virtual double area() const = 0;
};
struct Square : Shape {
  double s = 1;
  double area() const override { return s * s; }
};
struct Lazy : Shape {
  mutable std::optional<double> a;
  double area() const override {
    if (!a)
      a = 2;
    return *a;
  }
};
struct Item {
  virtual ~Item() = default;
  virtual int get() const { return 1; }
};
struct Fixed : Item {
  int n = 2;
  int get() const override { return n; }
};
struct Counted : Item {
  mutable std::atomic<int> n{0};
  int get() const override { return ++n; }
};
struct Leaf final {
  int n = 1;
};
struct Plain {
  int n = 1;
};
struct Sub : Plain {
  mutable int cache = 0;
};
struct Deep {
  virtual ~Deep() = default;
  virtual int get() const { return 0; }
};
struct Middle : Deep {
  int m = 0;
};
template <typename T>
struct Memo : Middle {
  mutable T memo{};
  int get() const override {
    memo = 1;
    return 1;
  }
};
struct Log {
  virtual ~Log() = default;
  virtual void write() = 0;
};
struct FileLog : Log {
  int lines = 0;
  void write() override { ++lines; }
};

int kept1(std::shared_ptr<const Item> i) {
  {
    std::jthread t([i] { return i->get(); });
  }
  return i->get();
}

int kept2(std::shared_ptr<const Leaf> i) {
  {
    std::jthread t([i] { return i->n; });
  }
  return i->n;
}

int kept3(std::shared_ptr<const Plain> i) {
  {
    std::jthread t([i] { return i->n; });
  }
  return i->n;
}
const Item Global{};

int kept4() {
  return Global.get();
}

double ended1(std::shared_ptr<const Shape> i) {
  {
    std::jthread t([i] { return i->area(); }); // expected-error {{'i' is copied into a thread, and 'Shape' can be changed by two threads at once [weavec-safe:thread-send]}}
  }
  return i->area();
}

int ended2(std::shared_ptr<const Deep> i) {
  {
    std::jthread t([i] { return i->get(); }); // expected-error {{'i' is copied into a thread, and 'Deep' can be changed by two threads at once [weavec-safe:thread-send]}}
  }
  return i->get();
}

int ended3() {
  std::shared_ptr<const Deep> i = std::make_shared<Memo<int>>();
  {
    std::jthread t([i] { return i->get(); }); // expected-error {{'i' is copied into a thread, and 'Deep' can be changed by two threads at once [weavec-safe:thread-send]}}
  }
  return i->get();
}
const std::shared_ptr<const Shape> ended4 = std::make_shared<Lazy>(); // expected-error {{every thread can reach the global 'ended4', and 'std::shared_ptr<const Shape>' is not safe to share [weavec-safe:thread-share]}}

void ended5(std::shared_ptr<Log> l) {
  {
    std::jthread t([l] { l->write(); }); // expected-error {{'l' is copied into a thread, and 'Log' can be changed by two threads at once [weavec-safe:thread-send]}}
  }
  l->write();
}

double ended6(std::unique_ptr<const Shape> i) {
  double d = 0;
  {
    std::jthread t([&] { d = i->area(); });
    std::jthread u([&] { (void)i->area(); }); // expected-error {{'i' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  }
  return d;
}
const Deep ended7{};
int b7f() {
  return ended7.get();
}

void ended8(std::shared_ptr<Log> l) {
  std::shared_ptr<const Log> c = l; // expected-error {{a 'std::shared_ptr<const Log>' is made from one that can still change the object [weavec-safe:thread-share]}}
  l->write();
}
