// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 194: `std::replace` only compares what it looks for, and
// keeps what it puts there.
#include <algorithm>
#include <string_view>
#include <string>
#include <vector>
#include <weavec.h>
struct Block { std::vector<Block *> before; int n = 0;
  void kept(Block &from, Block &to) { std::ranges::replace(before, &from, &to); } // expected-error {{the address of 'to' is kept by 'this->before', and 'kept' only borrows it [weavec-safe:escape]}} // expected-error {{'this->before' would keep a borrow of the parameter 'to', which is lent for the call only [weavec-safe:escape]}}
  void kept2(Block &from, Block &to) { std::replace(before.begin(), before.end(), &from, &to); } // expected-error {{'this->before.begin()' would keep a borrow of the parameter 'to', which is lent for the call only [weavec-safe:escape]}}
  void said(Block &from, Block &WEAVEC_ESCAPES to) { std::ranges::replace(before, &from, &to); }
  void said2(Block &from, Block &WEAVEC_ESCAPES to) { std::replace(before.begin(), before.end(), &from, &to); }
};
void local(std::vector<Block *> &v, Block &WEAVEC_ESCAPES to) { Block here; std::ranges::replace(v, &here, &to); }
void local2(std::vector<Block *> &v, Block &from) { Block here; std::ranges::replace(v, &from, &here); } // expected-error {{a borrow of 'here' is stored in 'v', which outlives it [weavec-safe:escape]}}
void copied(const std::vector<Block *> &v, std::vector<Block *> &out, Block &from, Block &WEAVEC_ESCAPES to) { std::ranges::replace_copy(v, std::back_inserter(out), &from, &to); } // ok
void text(std::vector<std::string_view> &v) { std::string s = "a"; std::ranges::replace(v, std::string_view(s), std::string_view("b")); }
void text2(std::vector<std::string_view> &v) { std::string s = "a"; std::ranges::replace(v, std::string_view("b"), std::string_view(s)); } // expected-error {{a borrow of 's' is stored in 'v', which outlives it [weavec-safe:escape]}}
