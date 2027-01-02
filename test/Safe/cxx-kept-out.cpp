// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 amendment 2: what a function leaves in an object of its caller's is
// good when it returns: it does not change afterwards what that is of.
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
#include <weavec/task.h>
weavec::task<void> put(std::string &to) { co_await weavec::yield(); to = std::string(100, 'b'); }
void g2(std::string &WEAVEC_ESCAPES from, std::string_view &out) { out = from; from = std::string(50, 'x'); } // expected-error {{'out' keeps a borrow of 'from', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
void g3(std::string &WEAVEC_ESCAPES from, std::vector<std::string_view> &out) { out.push_back(from); from = std::string(50, 'x'); } // expected-error {{'out' keeps a borrow of 'from', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
void g4(weavec::scope &in, std::string &WEAVEC_ESCAPES from) { in.spawn(put(from)); from = std::string(50, 'x'); }
void g5(weavec::scope &in, std::vector<std::string> &WEAVEC_ESCAPES from) { in.spawn(put(from[0])); from.clear(); } // expected-error {{'in' keeps a borrow of 'from', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void g6(std::string &WEAVEC_ESCAPES from, std::string_view &out) { from = std::string(50, 'x'); out = from; }
struct H { std::string_view at; };
void g7(std::string &WEAVEC_ESCAPES from, H &out) { out.at = from; from = std::string(50, 'x'); } // expected-error {{'out.at' keeps a borrow of 'from', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
void g8(std::string &WEAVEC_ESCAPES from, H *out) { out->at = from; from.clear(); from.shrink_to_fit(); } // expected-error {{'out.at' keeps a borrow of 'from', which 'clear' may have changed [weavec-safe:stale-borrow]}}
