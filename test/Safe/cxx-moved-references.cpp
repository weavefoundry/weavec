// RFC 0044, amendment 29: what a reference parameter names is there after it was
// moved, and may be assigned or reset.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <memory>
#include <string>
#include <vector>
#include <weavec.h>
namespace part0 {
void take(std::string s);
void a1(std::string &p) {
  take(std::move(p));
  p.clear();
}
void a2(std::string &p) {
  take(std::move(p));
  p = "x";
}
void a3(std::string &p) {
  std::string q = std::move(p);
  p.clear();
}
void a4(std::vector<std::string> &v, std::string &p) {
  v.push_back(std::move(p));
  p.clear();
}
std::size_t a5(std::string &p) {
  take(std::move(p));
  p.clear();
  return p.size();
}
std::size_t a6(std::string &p) {
  take(std::move(p));
  p = "a";
  return p.size();
}
std::size_t a7(std::string &p) {
  take(std::move(p));
  p.clear();
  return p.size();
}
std::size_t a8(std::vector<int> &p) {
  std::vector<int> q = std::move(p);
  p.clear();
  return p.size() + q.size();
}
std::size_t a9(std::vector<int> &p) {
  std::vector<int> q = std::move(p);
  // expected-error@+1 {{'p' is used after it was moved [weavec-safe:owner-moved]}}
  return p.size() + q.size();
}
struct Pt {
  std::string a, b;
};
std::size_t b1(Pt &p) {
  Pt q = std::move(p);
  // expected-error@+1 {{'p' is used after it was moved [weavec-safe:owner-moved]}}
  return p.a.size() + q.a.size();
}
std::size_t b2(Pt &p) {
  Pt q = std::move(p);
  p = {};
  return p.a.size() + q.a.size();
}
std::size_t b3(Pt &p) {
  Pt q = std::move(p);
  p.a.clear();
  // expected-error@+1 {{'p.b' is left moved when the function returns [weavec-safe:owner-moved]}}
  return p.a.size() + q.a.size();
}
std::size_t b4(Pt &p) {
  Pt q = std::move(p);
  p.a.clear();
  // expected-error@+1 {{'b' is used after it was moved [weavec-safe:owner-moved]}}
  return p.b.size() + q.a.size();
}
std::size_t b5(Pt &p) {
  const std::string &a = p.a;
  Pt q = std::move(p);
  p = {};
  // expected-error@+1 {{'a' points into 'p', which was moved [weavec-safe:stale-borrow]}}
  return a.size() + q.a.size();
}
std::size_t b6(std::string &p) {
  std::string_view a = p;
  std::string q = std::move(p);
  p = {};
  // expected-error@+1 {{'a' points into 'p', which was moved [weavec-safe:stale-borrow]}}
  return a.size() + q.size();
}
std::size_t b7(std::string &p) {
  std::string &a = p;
  std::string q = std::move(p);
  // expected-error@+2 {{'a' points into 'p', which was moved [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{'p' is left moved when the function returns [weavec-safe:owner-moved]}}
  return a.size() + q.size();
}
std::size_t b8(std::string &p) {
  std::string &a = p;
  std::string q = std::move(p);
  p = "x";
  // expected-error@+1 {{'a' points into 'p', which was moved [weavec-safe:stale-borrow]}}
  return a.size() + q.size();
}
std::size_t b9(std::string &p) {
  auto f = [&] { return p.size(); };
  std::string q = std::move(p);
  // expected-error@+2 {{'f' points into 'p', which was moved [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{'p' is left moved when the function returns [weavec-safe:owner-moved]}}
  return f() + q.size();
}
void c1(std::string &p, std::vector<std::string> &out) {
  while (out.size() < 4) {
    out.push_back(std::move(p));
    p.clear();
    p += 'x';
  }
}
void c2(std::string &p, std::vector<std::string> &out) {
  while (out.size() < 4) {
    // expected-error@+1 {{'p' is used after it was moved [weavec-safe:owner-moved]}}
    out.push_back(std::move(p));
  }
}
void c3(std::string &p, std::vector<std::string> &out, bool b) {
  out.push_back(std::move(p));
  if (b)
    p.clear();
  // expected-error@+1 {{'p' is used after it was moved [weavec-safe:owner-moved]}}
  p += 'x';
}
void sink(std::string &&s);
void c4(std::string &p) {
  sink(std::move(p));
  p.clear();
  p += 'x';
}
void c5(std::string &&p) {
  sink(std::move(p));
  p.clear();
  p += 'x';
}
void c6(std::unique_ptr<int> &p) {
  auto q = std::move(p);
  // expected-error@+1 {{'p' is used after it was moved [weavec-safe:owner-moved]}}
  if (p)
    *p = 1;
  p = std::move(q);
  if (p)
    *p = 2;
}
} // namespace part0
namespace part1 {
struct Pt {
  std::string a, b;
};
std::size_t a1(Pt p) {
  Pt q = std::move(p);
  p.a.clear();
  return p.a.size() + q.a.size();
}
std::size_t a2(Pt &p) {
  Pt q = std::move(p);
  p.a.clear();
  // expected-error@+1 {{'p.b' is left moved when the function returns [weavec-safe:owner-moved]}}
  return p.a.size() + q.a.size();
}
std::size_t a3(Pt &&p) {
  Pt q = std::move(p);
  p.a.clear();
  return p.a.size() + q.a.size();
}
std::size_t a4(Pt p) {
  Pt q = std::move(p);
  p.a = "x";
  return p.a.size() + q.a.size();
}
std::size_t a5(Pt &p) {
  Pt q = std::move(p);
  p.a = "x";
  // expected-error@+1 {{'p.b' is left moved when the function returns [weavec-safe:owner-moved]}}
  return p.a.size() + q.a.size();
}
std::size_t a6(Pt &p) {
  Pt q = std::move(p);
  p.a = "x";
  p.b = "y";
  return p.b.size() + q.a.size();
}
struct M {
  Pt p;
  std::size_t f() {
    Pt q = std::move(p);
    // expected-error@+1 {{'p' is used after it was moved [weavec-safe:owner-moved]}}
    p.a = "x";
    p.b = "y";
    return p.b.size() + q.a.size();
  }
  std::size_t g() {
    Pt q = std::move(p);
    // expected-error@+1 {{'p' is used after it was moved [weavec-safe:owner-moved]}}
    p.a.clear();
    return p.a.size() + q.a.size();
  }
};
std::size_t b1(Pt &p) {
  Pt q = std::move(p);
  p.a = "x";
  // expected-error@+1 {{'b' is used after it was moved [weavec-safe:owner-moved]}}
  return p.b.size() + q.a.size();
}
struct Base {
  std::string a;
};
struct De : Base {
  std::string b;
};
std::size_t b2(De &p) {
  De q = std::move(p);
  p.b = "x";
  // expected-error@+1 {{'p' is used after it was moved [weavec-safe:owner-moved]}}
  return p.a.size() + q.a.size();
}
void b3(Pt &p, std::vector<Pt> &out) {
  out.push_back(std::move(p));
  p.a = "x";
  // expected-error@+1 {{'p' is used while its member 'b' is moved [weavec-safe:owner-moved]}}
  out.push_back(std::move(p));
// expected-error@+1 {{'p' is left moved when the function returns [weavec-safe:owner-moved]}}
}
void b4(Pt &p, std::vector<Pt> &out) {
  out.push_back(std::move(p));
  p.a = "x";
  p.b = "x";
  out.push_back(std::move(p));
// expected-error@+1 {{'p' is left moved when the function returns [weavec-safe:owner-moved]}}
}
} // namespace part1
