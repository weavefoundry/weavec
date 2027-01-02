// RFC 0053 amendment 128: a handler is reached with the locals of its `try`
// block ended, and their locks given back. Also: a pointer or a view that is
// assigned through a reference to it.
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using S = std::string;
using V = std::string_view;
void may();
char c1() {
  V v;
  V &q = v;
  {
    S s = "a";
    q = s;
  }
  return v[0]; // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char c2() {
  S a = "a";
  S *p = &a;
  S *&q = p;
  {
    S b = "b";
    q = &b;
  }
  return (*p)[0]; // expected-error {{'p' points into 'b', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char c3() {
  S a = "a";
  S *p = &a;
  auto &q = p;
  {
    S b = "b";
    q = &b;
  }
  return (*p)[0]; // expected-error {{'p' points into 'b', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char c4() {
  S a = "a";
  const S *p = &a;
  const S **q = &p;
  {
    S b = "b";
    *q = &b;
  }
  return (*p)[0]; // expected-error {{'p' points into 'b', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char c5() {
  V v;
  auto f = [&v]() -> V & { return v; };
  {
    S s = "a";
    f() = s;
  }
  return v[0]; // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char c6() {
  S a = "a";
  S *p = &a;
  auto f = [&] {
    S *&r = p;
    return [&r](S &b) { r = &b; }; // expected-error {{the address of 'b' is kept by 'r', and 'c6' only borrows it [weavec-safe:escape]}}
  };
  {
    S b = "b";
    p = &b;
  }
  return (*p)[0]; // expected-error {{'p' points into 'b', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char t1() {
  V v;
  try {
    S s = "x";
    v = s;
    throw 1;
  } catch (int) {
    return v[0]; // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
  }
}
char t2() {
  V v;
  try {
    S s = "x";
    v = s;
    may();
    v = "ok";
  } catch (...) {
    return v[0]; // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
  }
  return v[0];
}
char t3() {
  auto p = std::make_unique<S>("a");
  try {
    auto q = std::move(p);
    may();
    p = std::move(q);
  } catch (...) {
    return (*p)[0]; // expected-error {{'p' is used after it was moved [weavec-safe:owner-moved]}}
  }
  return 0;
}
char t4() {
  S s = "abc";
  V v = s;
  try {
    s.push_back('c');
    may();
    v = "l";
  } catch (...) {
    return v[0]; // expected-error {{'v' points into 's', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  }
  return 0;
}
char t5() {
  S s = "abc";
  V v = s;
  try {
    s.push_back('c');
    throw 1;
  } catch (...) {
    return v[0]; // expected-error {{'v' points into 's', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  }
  return 0;
}
char t6() {
  std::vector<S> k{"a"};
  V v = "x";
  try {
    v = k[0];
    k.clear();
    may();
    v = "b";
  } catch (...) {
    return v[0]; // expected-error {{'v' points into 'k', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  }
  return 0;
}
char t7() {
  V v;
  try {
    S s = "x";
    v = s;
    may();
    v = "ok";
  } catch (...) {
  }
  return v[0]; // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char t8() {
  V v = "x";
  try {
    std::unique_ptr<S> s = std::make_unique<S>("k");
    v = *s;
    if (v.empty())
      throw 1;
    v = "ok";
  } catch (...) {
  }
  return v[0]; // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
struct L {
  std::mutex m;
  std::vector<int> d;
  void bad() {
    try {
      std::lock_guard g(m);
      d.push_back(1);
      may();
    } catch (...) {
      d.push_back(2); // expected-error {{'d' is used without a lock on 'm' [weavec-safe:lock-held]}}
    }
  }
  void good() {
    try {
      std::lock_guard g(m);
      d.push_back(1);
      may();
    } catch (...) {
      std::lock_guard g(m);
      d.push_back(2);
    }
  }
};
char k1() {
  V v = "x";
  try {
    S s = "x";
    v = s;
    may();
    v = "ok";
  } catch (...) {
    v = "z";
  }
  return v[0];
} // ok
char k2() {
  S s = "x";
  V v = s;
  try {
    S t = "x";
    may();
    v = "ok";
  } catch (...) {
  }
  return v[0];
} // ok
char k3() {
  auto p = std::make_unique<S>("a");
  try {
    S t = "q";
    may();
    auto q = std::move(p);
    may();
    return (*q)[0];
  } catch (const int &e) {
    return 'x';
  }
} // ok
int k4() {
  int n = 0;
  try {
    std::jthread t([&] { ++n; });
    may();
  } catch (...) {
    ++n;
  }
  return n;
} // ok
char t9() {
  V v = "x";
  for (int i = 0; i < 3; ++i) {
    try {
      S s = "x";
      v = s;
      may();
      v = "ok";
    } catch (...) {
      continue;
    }
  }
  return v[0]; // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char t10() {
  V v = "x";
  try {
    try {
      S s = "x";
      v = s;
      may();
      v = "ok";
    } catch (int) {
      return 0;
    }
  } catch (...) {
    return v[0]; // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
  }
  return v[0];
}
char t11() {
  V v = "x";
  try {
    try {
      may();
    } catch (int) {
      S s = "q";
      v = s;
      throw;
    }
  } catch (...) {
    return v[0]; // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
  }
  return v[0];
}
char c7() {
  S a = "a";
  S *p = &a;
  S *&q = p;
  S c = "c";
  q = &c;
  return (*p)[0];
} // ok
char c8() {
  S a = "a";
  const char *p = a.c_str();
  const char *&q = p;
  {
    S b = "b";
    q = b.c_str();
  }
  return *p; // expected-error {{'p' points into 'b', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
