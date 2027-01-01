// RFC 0053, amendment 271: a call keeps a borrow of what a pointer refers
// to only in an object whose type shows a place for it, or says so.
//
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
struct Base {
  virtual ~Base() = default;
  virtual int get() const = 0;
};
struct Handle {
  std::uint64_t offset = 0, size = 0;
};
struct Of : Base {
  const Handle *h;
  explicit Of(const Handle *h WEAVEC_LIFETIMEBOUND) : h(h) {}
  int get() const override { return (int)h->size; }
};
struct Builder {
  std::shared_ptr<const Base> base;
  std::string buffer;
};
// expected-error@+1 {{'b->base' would keep a borrow of what 'h' points to, which its type does not show [weavec-safe:escape]}}
void d1(Builder *b, Handle *h) { b->base = std::make_shared<Of>(h); }
void d2(std::shared_ptr<const Base> *b, Handle *h) {
  // expected-error@+1 {{'*b' would keep a borrow of what 'h' points to, which its type does not show [weavec-safe:escape]}}
  *b = std::make_shared<Of>(h);
}
// expected-error@+1 {{'b.base' would keep a borrow of the parameter 'h', which its type does not show [weavec-safe:escape]}}
void d3(Builder &b, const Handle &h) { b.base = std::make_shared<Of>(&h); }
struct Slice {
  std::string_view view;
};
void d4(Slice *s, std::uint32_t *n) {
  // expected-error@+1 {{'s->view' would keep a borrow of what 'n' points to, which its type does not show [weavec-safe:escape]}}
  s->view = std::string_view(reinterpret_cast<const char *>(n), 4);
}
struct Fn {
  std::function<int()> f;
};
void d5(Fn *s, const Handle *n) {
  // expected-error@+1 {{the lambda is kept by 's->f' and captures 'n', a pointer [weavec-safe:escape]}}
  s->f = [n] { return (int)n->size; };
}
void u1(Builder *b, Handle *h);
void u2(std::shared_ptr<const Base> *b, Handle *h);
void u3(Builder &b, const Handle &h);
bool u4(Slice *s, std::uint32_t *n);
void u5(Fn *s, const Handle *n);
void u6(std::vector<std::shared_ptr<const Base>> *b, const Handle *n);
void u7(Builder &b, const Handle &WEAVEC_ESCAPES h);
void u8(Builder &b, const std::string &h);
void u9(Slice *b, const std::string &h);
void u10(Slice *b, char *h);
void c1(Builder &b) {
  Handle h;
  u1(&b, &h);
}
void c2(std::shared_ptr<const Base> &b) {
  Handle h;
  u2(&b, &h);
}
void c3(Builder &b) {
  Handle h;
  u3(b, h);
}
void c4(Slice &b) {
  std::uint32_t h = 0;
  u4(&b, &h);
}
void c5(Fn &b) {
  Handle h;
  u5(&b, &h);
}
void c6(std::vector<std::shared_ptr<const Base>> &b) {
  Handle h;
  u6(&b, &h);
}
void c7(Builder &b) {
  Handle h;
  // expected-error@+1 {{a borrow of 'h' is stored in 'b', which outlives it [weavec-safe:escape]}}
  u7(b, h);
}
void c8(Builder &b) {
  std::string h;
  u8(b, h);
}
void c9(Slice &b) {
  std::string h;
  u9(&b, h);
}
void c10(Slice &b) {
  char h = 'a';
  // expected-error@+1 {{a borrow of 'h' is stored in 'b', which outlives it [weavec-safe:escape]}}
  u10(&b, &h);
}
struct Large {
  char name[16];
  int n;
};
void u11(Slice *b, const Large &h);
void c11(Slice &b) {
  Large h{};
  u11(&b, h);
}
