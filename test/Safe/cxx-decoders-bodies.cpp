// RFC 0053, amendment 271: the bodies of functions that store a borrow in
// an object whose type does not show it.
//
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
struct Slice {
  std::string_view view;
};
struct Large {
  char name[16];
  int n;
};
// expected-error@+1 {{'s->view' would keep a borrow of the parameter 'h', which is lent for the call only [weavec-safe:escape]}}
void e1(Slice *s, const std::string &h) { s->view = h; }
// expected-error@+1 {{'s->view' would keep a borrow of the parameter 'h.name', which is lent for the call only [weavec-safe:escape]}}
void e2(Slice *s, const Large &h) { s->view = std::string_view(h.name, 4); }
void e3(Slice *s, const Large *h) {
  s->view = std::string_view(h->name, 4);
} // callers
void e4(std::string_view *s, std::string_view *in) {
  // expected-error@+1 {{'*s' would keep a borrow of what 'in' points to, which its type does not show [weavec-safe:escape]}}
  *s = std::string_view(reinterpret_cast<const char *>(in), 4);
}
void e5(std::string_view &s, std::string_view &in) {
  // expected-error@+1 {{'s' would keep a borrow of the parameter 'in', which its type does not show [weavec-safe:escape]}}
  s = std::string_view(reinterpret_cast<const char *>(&in), 4);
}
void e6(std::string_view &s, int &in) {
  // expected-error@+1 {{'s' would keep a borrow of the parameter 'in', which its type does not show [weavec-safe:escape]}}
  s = std::string_view(reinterpret_cast<const char *>(&in), 4);
}
void e7(std::string_view &s, std::string_view &in) {
  s = in.substr(1);
  in.remove_prefix(1);
}
void e8(std::string_view *s, std::string_view *in) {
  *s = in->substr(1);
  *in = *s;
}
void e9(std::span<const std::byte> *s, int *in) {
  // expected-error@+1 {{'*s' would keep a borrow of what 'in' points to, which its type does not show [weavec-safe:escape]}}
  *s = std::as_bytes(std::span<int>(in, 1));
}
struct Cur {
  std::string_view rest;
};
bool e10(Cur *in, std::string_view *out) {
  *out = in->rest.substr(0, 1);
  return true;
}
bool e11(Cur *in, std::string_view *out) {
  // expected-error@+1 {{'*out' would keep a borrow of what 'in.rest' points to, which its type does not show [weavec-safe:escape]}}
  *out = std::string_view(reinterpret_cast<const char *>(&in->rest), 1);
  return true;
}
bool e12(Cur &in, std::string_view &out) {
  std::string_view &r = in.rest;
  out = r;
  return true;
}
bool e13(const Cur *in, std::vector<std::string_view> *out) {
  out->push_back(in->rest);
  return true;
}
bool e14(const std::unique_ptr<Cur> *in, std::vector<std::string_view> *out) {
  out->push_back((*in)->rest);
  return true;
}
