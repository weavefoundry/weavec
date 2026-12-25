// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note -w -ferror-limit=0 %s
//
// RFC 0053 amendment 83: a callable kept in the object it captured does not
// change the members that keep such callables, itself among them, while it
// runs; and it is kept there only if nothing copies or moves the object.
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

using Task = std::function<void()>;
#define PINNED(T)                                                              \
  T(const T &) = delete;                                                       \
  T &operator=(const T &) = delete;

// not pinned
struct N1 {
  N1() {
    one = [this] { ++n; }; // expected-error {{the lambda is kept by 'this->one' and captures 'this' [weavec-safe:escape]}}
  }
  Task one;
  int n = 0;
};
struct N2 {
  PINNED(N2) N2() {
    one = [this] { list.clear(); }; // expected-error {{the lambda is kept in 'one' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
  }
  Task one;
  std::vector<Task> list;
  int n = 0;
};
struct N3 {
  PINNED(N3) N3() {
    list.push_back([this] { list.push_back([] {}); }); // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
  }
  std::vector<Task> list;
  int n = 0;
};
struct N4 {
  PINNED(N4) N4() {
    list.push_back([this] { reset(); }); // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
  }
  void reset() { list.clear(); }
  std::vector<Task> list;
  int n = 0;
};
struct N5 {
  PINNED(N5) N5() {
    list.push_back([this] { outside(*this); }); // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}} expected-error {{'*this' holds a callable that uses 'this object', and 'outside' may keep a copy of it [weavec-safe:escape]}}
  }
  static void outside(N5 &);
  std::vector<Task> list;
  int n = 0;
};
struct N6 {
  PINNED(N6) N6() {
    list.push_back([this] { virt(); }); // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' through 'virt' while it runs [weavec-safe:escape]}}
  }
  virtual void virt();
  std::vector<Task> list;
  int n = 0;
};
struct N7 {
  PINNED(N7) N7() {
    list.push_back([this] { one = nullptr; }); // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'one' while it runs [weavec-safe:escape]}}
  }
  Task one;
  std::vector<Task> list;
  int n = 0;
};
struct N8 {
  PINNED(N8) N8() {
    list.push_back([this] { h.reset(); }); // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'h' while it runs [weavec-safe:escape]}}
  }
  struct H {
    std::vector<Task> t;
    void reset() { t.clear(); }
  } h;
  std::vector<Task> list;
  int n = 0;
};
struct N9 {
  PINNED(N9) N9() {
    list.push_back([this] { self().list.clear(); }); // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' through 'clear' while it runs [weavec-safe:escape]}}
  }
  N9 &self() { return *this; }
  std::vector<Task> list;
  int n = 0;
};
struct N10 {
  PINNED(N10) N10() {
    list.push_back([this] { // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
      std::vector<Task> &l = list;
      l.clear();
    });
  }
  std::vector<Task> list;
  int n = 0;
};
struct N11 {
  PINNED(N11) N11() {
    list.push_back([this] { // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
      std::vector<Task> *l = &list;
      l->clear();
    });
  }
  std::vector<Task> list;
  int n = 0;
};
struct N12 {
  PINNED(N12) N12() {
    list.push_back([this] { // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
      for (auto &t : list)
        t = [] {};
    });
  }
  std::vector<Task> list;
  int n = 0;
};
struct N13 {
  PINNED(N13) N13() {
    list.push_back([this] { auto t = std::move(list); }); // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}} expected-error {{'list' is left moved when the function returns [weavec-safe:owner-moved]}}
  }
  std::vector<Task> list;
  int n = 0;
};
struct N14 {
  PINNED(N14) N14() {
    list.push_back([this] { // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
      std::vector<Task> t;
      std::swap(t, list);
    });
  }
  std::vector<Task> list;
  int n = 0;
};
struct N15 {
  PINNED(N15) N15() {
    list.push_back([this] { // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
      auto f = [this] { list.clear(); };
      f();
    });
  }
  std::vector<Task> list;
  int n = 0;
};
struct N16 {
  PINNED(N16) N16() {
    list.push_back([this] { // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
      std::for_each(v.begin(), v.end(), [this](int) { list.clear(); });
    });
  }
  std::vector<Task> list;
  std::vector<int> v;
};
struct N17 {
  PINNED(N17) N17() {
    list.push_back([this] { a(); }); // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
  }
  void a() { b(); }
  void b() { list.erase(list.begin()); }
  std::vector<Task> list;
};
struct N18 {
  PINNED(N18) N18() {
    list.push_back([this] { a(list); }); // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
  }
  static void a(std::vector<Task> &l) { l.clear(); }
  std::vector<Task> list;
};
struct N19 {
  PINNED(N19) N19() {
    list.push_back([p = this] { p->list.clear(); }); // expected-error {{the lambda may change 'this object', which is passed with it [weavec-safe:call-alias]}} expected-error {{the lambda is kept by 'this->list' and captures 'p', a pointer [weavec-safe:escape]}}
  }
  std::vector<Task> list;
};
struct N20 {
  PINNED(N20) N20() {
    list.push_back([&self = *this] { self.list.clear(); }); // expected-error {{the lambda may change 'this object', which is passed with it [weavec-safe:call-alias]}} expected-error {{the lambda is kept by 'this->list' and captures 'self' by reference [weavec-safe:escape]}}
  }
  std::vector<Task> list;
};
struct N21 {
  PINNED(N21) N21() { list.push_back(std::bind(&N21::clear, this)); } // expected-error {{'std::bind(&N21::clear, this)' may change 'this object', which is passed with it [weavec-safe:call-alias]}} expected-error {{'std::bind(&N21::clear, this)' is kept by 'this->list' and holds a borrow of 'this object' [weavec-safe:escape]}}
  void clear() { list.clear(); }
  std::vector<Task> list;
};
struct N22 {
  PINNED(N22) N22() { list.push_back(std::bind_front(&N22::clear, this)); } // expected-error {{'std::bind_front(&N22::clear, this)' may change 'this object', which is passed with it [weavec-safe:call-alias]}} expected-error {{'std::bind_front(&N22::clear, this)' is kept by 'this->list' and holds a borrow of 'this object' [weavec-safe:escape]}}
  void clear() { list.clear(); }
  std::vector<Task> list;
};
struct N23 {
  PINNED(N23) N23() {
    list.push_back([this] { list[0] = [] {}; }); // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
  }
  std::vector<Task> list;
};
struct N24 {
  PINNED(N24) N24() {
    list.push_back([this] { std::exchange(list, {}); }); // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
  }
  std::vector<Task> list;
};
struct N25 {
  PINNED(N25) N25() {
    list["a"] = [this] { list["b"]; }; // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
  }
  std::map<std::string, Task> list;
};
struct N26 {
  PINNED(N26) N26() {
    list["a"] = [this] { // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
      auto &t = list["a"];
      t = nullptr;
    };
  }
  std::map<std::string, Task> list;
};
struct N27 {
  PINNED(N27) N27() {
    list.push_back([this] { list.pop_back(); }); // expected-error {{the lambda is kept in 'list' of the object it captures, and may change 'list' while it runs [weavec-safe:escape]}}
  }
  std::vector<std::unique_ptr<int>> q;
  std::vector<Task> list;
};
struct B28 {
  std::vector<Task> list;
  int n = 0;
};
struct N28 : B28 {
  PINNED(N28) N28() {
    list.push_back([this] { ++n; }); // expected-error {{the lambda is kept by 'this->list' and captures 'this' [weavec-safe:escape]}}
  }
};
struct B29 {
  PINNED(B29) B29() = default;
  std::vector<Task> list;
  virtual ~B29();
};
struct N29 : B29 {
  N29() {
    list.push_back([this] { q.clear(); }); // expected-error {{the lambda is kept by 'this->list' and captures 'this' [weavec-safe:escape]}}
  }
  std::vector<int> q;
};
struct D30 {
  PINNED(D30) D30();
  ~D30() { list[0](); }
  std::vector<Task> list;
};
struct N31 {
  PINNED(N31) N31() {
    d.list.push_back([this] { q.clear(); }); // expected-error {{the lambda is kept by 'this->d.list' and captures 'this' [weavec-safe:escape]}}
  }
  D30 d;
  std::vector<int> q;
};
struct N32 {
  PINNED(N32) N32() {
    list.push_back([this] { ++n; }); // expected-error {{the lambda is kept by 'this->list' and captures 'this' [weavec-safe:escape]}}
  }
  ~N32() {}
  N32(N32 &&) = default;
  std::vector<Task> list;
  int n = 0;
};
