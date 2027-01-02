// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 165: a function takes what it is given to be apart, so two
// views of one object, or a view and the object, are not given together where one
// of the two may change it.
#include <span>
#include <string>
#include <string_view>
#include <vector>
struct Name { std::string text; };
struct Read { std::vector<std::span<const Name>> chunks; };
struct R1 { std::span<const Name> c; };
struct W1 { std::span<Name> c; };
void f1(R1, Name &);
void f2(Read, Name &);
void f3(std::span<const Name>, Name &);
void f4(std::vector<std::span<const Name>>, Name &);
void f5(const Read &, Name &);
void f6(const std::vector<std::span<const Name>> &, const std::vector<std::span<Name>> &);
void f7(std::span<const Name>, std::span<Name>);
void f8(const Name &, std::span<Name>);
void f9(const R1 &, const W1 &);
void f10(std::span<const Name>, std::span<const Name>);
void f11(std::span<const Name>, std::span<int>);
void given() {
  std::vector<Name> names(2);
  const Read read{{names}};
  const R1 r{names};
  const std::vector<std::span<Name>> write{names};
  f1(r, names[0]); // expected-error {{'names[0]', which 'f1' may change, may be what 'r' refers to [weavec-safe:call-alias]}}
  f2(read, names[0]); // expected-error {{'names[0]', which 'f2' may change, may be what 'read' refers to [weavec-safe:call-alias]}}
  f3(names, names[0]); // expected-error {{'names[0]', which 'f3' may change, may be what 'names' refers to [weavec-safe:call-alias]}}
  f4(read.chunks, names[0]); // expected-error {{'names[0]', which 'f4' may change, may be what 'read.chunks' refers to [weavec-safe:call-alias]}}
  f1(R1{names}, names[0]); // expected-error {{'names[0]', which 'f1' may change, may be what 'R1{names}' refers to [weavec-safe:call-alias]}}
  f2(Read{{names}}, names[0]); // expected-error {{'names[0]', which 'f2' may change, may be what 'Read{{names}}' refers to [weavec-safe:call-alias]}}
  f5(read, names[0]); // expected-error {{'names[0]', which 'f5' may change, may be what 'read' refers to [weavec-safe:call-alias]}}
  f6(read.chunks, write); // expected-error {{'f6' may change 'names' through 'write', which is passed with 'read.chunks' [weavec-safe:call-alias]}}
  f7(names, names); // expected-error {{'f7' may change 'names', which is passed with 'names' [weavec-safe:call-alias]}}
  f8(names[0], names); // expected-error {{'f8' may change 'names', which is passed with 'names[0]' [weavec-safe:call-alias]}}
}
void apart() {
  std::vector<Name> names(2);
  std::vector<Name> others(2);
  std::vector<int> numbers(2);
  const Read read{{names}};
  f1(R1{names}, others[0]);
  f5(read, others[0]);
  f7(names, others);
  f8(names[0], others);
  // Both only read.
  f10(names, names);
  f11(names, numbers);
  // The callee answers for two structs that each hold a view.
  f9(R1{names}, W1{names});
}
// (A copy of what is read goes with the object.)
void copied(const std::string &text, Name &name);
void copies() {
  std::vector<Name> names(2);
  copied(std::string(names[0].text), names[0]);
}
