// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046, amendment 66: what std::make_shared made and nothing else holds
// becomes a std::shared_ptr<const T> where it is returned or moved.
#include <map>
#include <memory>
#include <string>
#include <vector>
struct Env { std::map<std::string, int> vars; std::shared_ptr<const Env> up; int n = 0; };
using C = std::shared_ptr<const Env>;
int eval(const C &e);
int two(const C &a, const C &b);
C a1(const C &up) { auto in = std::make_shared<Env>(); in->up = up; return in; }
C a2(const C &up) { auto in = std::make_shared<Env>(); in->up = up; return std::move(in); }
int a3(const C &up) { auto in = std::make_shared<Env>(); in->up = up; return eval(in); } // expected-error {{a 'std::shared_ptr<const Env>' is made from one that can still change the object [weavec-safe:thread-share]}}
int a4(const C &up) { auto in = std::make_shared<Env>(); in->up = up; int r = eval(in); in->n = 3; return r; } // expected-error {{a 'std::shared_ptr<const Env>' is made from one that can still change the object [weavec-safe:thread-share]}}
int a5(const C &up) { auto in = std::make_shared<Env>(); in->up = up; return two(in, in); } // expected-error {{a 'std::shared_ptr<const Env>' is made from one that can still change the object [weavec-safe:thread-share]}} // expected-error {{a 'std::shared_ptr<const Env>' is made from one that can still change the object [weavec-safe:thread-share]}}
int a6(const C &up) { int s = 0; for (int i = 0; i < 3; ++i) { auto in = std::make_shared<Env>(); in->up = up; s += eval(in); } return s; } // expected-error {{a 'std::shared_ptr<const Env>' is made from one that can still change the object [weavec-safe:thread-share]}}
int a7(const C &up) { int s = 0; auto in = std::make_shared<Env>(); for (int i = 0; i < 3; ++i) { in->up = up; s += eval(in); } return s; } // expected-error {{a 'std::shared_ptr<const Env>' is made from one that can still change the object [weavec-safe:thread-share]}} // expected-error {{'in->up' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
C a8(const C &up, bool b) { auto in = std::make_shared<Env>(); if (b) { in->up = up; return in; } in->n = 2; return in; }
C a9(const C &up, std::vector<std::shared_ptr<Env>> &v) { auto in = std::make_shared<Env>(); v.push_back(in); return in; } // expected-error {{a 'std::shared_ptr<const Env>' is made from one that can still change the object [weavec-safe:thread-share]}}
