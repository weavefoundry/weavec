// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 249: a `thread_local` is used in place, by its name or by
// a function that returns it. A call ends the borrows into the globals that its
// body changes, and is not given one; where the body is not here, what it is
// given waits.
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <weavec.h>
namespace calls {
static std::vector<std::string> &strs() { thread_local std::vector<std::string> l; return l; }
static thread_local std::vector<std::string> gs;
struct Reg { std::vector<std::string> v; void clear() { v.clear(); } static Reg &get() { thread_local Reg r; return r; } };
size_t t1(const std::string &s) { strs().clear(); return s.size(); }
size_t t2(std::string_view s) { strs().clear(); return s.size(); }
size_t t3(const std::string &s) { Reg::get().clear(); return s.size(); }
size_t t4(const std::string &s) { gs = {}; return s.size(); }
size_t t5(const std::string &s);
size_t c1() { return t1(strs()[0]); } // expected-error {{'t1' may change the global 'l', which 'strs()[0]' points into [weavec-safe:call-alias]}}
size_t c2() { return t2(strs()[0]); } // expected-error {{'t2' may change the global 'l', which 'strs()[0]' points into [weavec-safe:call-alias]}}
size_t c3() { return t3(Reg::get().v[0]); } // expected-error {{'t3' may change the global 'r', which 'Reg::get().v[0]' points into [weavec-safe:call-alias]}}
size_t c4() { return t4(gs[0]); } // expected-error {{'t4' may change the global 'gs', which 'gs[0]' points into [weavec-safe:call-alias]}}
size_t c5() { return t5(gs[0]); }
size_t c6() { return t5(strs()[0]); }
size_t c7() { auto &r = Reg::get(); return t3(r.v[0]); } // expected-error {{'t3' may change the global 'r', which 'r.v[0]' points into [weavec-safe:call-alias]}}
size_t c8() { return t1(std::string(strs()[0])); }
} // namespace calls
namespace accessors {
static std::vector<std::string> &strs() { thread_local std::vector<std::string> l; return l; }
static std::map<int, std::string> &m() { thread_local std::map<int, std::string> l; return l; }
static std::unique_ptr<std::string> &up() { thread_local std::unique_ptr<std::string> l; return l; }
void take(const std::string &s);
void other();
size_t a1() { const std::string &s = strs()[0]; strs().push_back("x"); return s.size(); } // expected-error {{'s' points into the global 'l', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
size_t a2() { std::string_view s = strs()[0]; strs().clear(); return s.size(); } // expected-error {{'s' points into the global 'l', which 'clear' may have changed [weavec-safe:stale-borrow]}}
size_t a3() { std::string_view s = strs()[0]; other(); return s.size(); } // expected-error {{'s' points into the global 'l', which the call to 'other' may change [weavec-safe:stale-borrow]}}
size_t a4() { std::string_view s = strs()[0]; return s.size(); }
void a5() { take(strs()[0]); }
void a6() { for (auto &s : strs()) other(); } // expected-error {{the loop over 'strs()' continues after the call to 'other', which may change what the global 'l' owns [weavec-safe:stale-borrow]}}
void a7() { for (auto &s : strs()) s += "x"; }
void a8() { for (auto &s : strs()) strs().push_back(s); } // expected-error {{the loop over 'strs()' continues after 'push_back' may have changed the global 'l' [weavec-safe:stale-borrow]}}
size_t a9() { std::string *p = up().get(); up() = std::make_unique<std::string>("b"); return p->size(); } // expected-error {{'p' points into the global 'l', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
std::string_view a10() { return strs()[0]; } // expected-error {{a borrow of 'l', which is thread_local, is returned, and its type 'std::string_view' does not show it [weavec-safe:escape]}}
void a11() { strs().push_back(strs()[0]); }
void a12() { m()[1] = m()[2]; }
size_t a13() { auto &v = strs(); v.push_back("a"); std::string_view s = v[0]; v.push_back("b"); return s.size(); } // expected-error {{'s' points into the global 'l', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
size_t a14() { auto &v = strs(); const std::string &s = v[0]; strs().push_back("b"); return s.size(); } // expected-error {{'s' points into the global 'l', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void a15() { std::function<void()> f = [] { strs().clear(); }; const std::string &s = strs()[0]; f(); take(s); } // expected-error {{'s' points into the global 'l', which the call to the lambda may change [weavec-safe:stale-borrow]}}
} // namespace accessors
namespace direct {
static thread_local std::vector<std::string> strs;
static thread_local std::map<int, std::string> m;
static thread_local std::unique_ptr<std::string> up;
void take(const std::string &s);
void other();
size_t a1() { const std::string &s = strs[0]; strs.push_back("x"); return s.size(); } // expected-error {{'s' points into the global 'strs', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
size_t a2() { std::string_view s = strs[0]; strs.clear(); return s.size(); } // expected-error {{'s' points into the global 'strs', which 'clear' may have changed [weavec-safe:stale-borrow]}}
size_t a3() { std::string_view s = strs[0]; other(); return s.size(); } // expected-error {{'s' points into the global 'strs', which the call to 'other' may change [weavec-safe:stale-borrow]}}
size_t a4() { std::string_view s = strs[0]; return s.size(); }
void a5() { take(strs[0]); }
void a6() { for (auto &s : strs) other(); } // expected-error {{the loop over 'strs' continues after the call to 'other', which may change what the global 'strs' owns [weavec-safe:stale-borrow]}}
void a7() { for (auto &s : strs) s += "x"; }
void a8() { for (auto &s : strs) strs.push_back(s); } // expected-error {{the loop over 'strs' continues after 'push_back' may have changed the global 'strs' [weavec-safe:stale-borrow]}}
size_t a9() { std::string *p = up.get(); up = std::make_unique<std::string>("b"); return p->size(); } // expected-error {{'p' points into the global 'up', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
std::string_view a10() { return strs[0]; } // expected-error {{a borrow of 'strs', which is thread_local, is returned, and its type 'std::string_view' does not show it [weavec-safe:escape]}}
void a11() { strs.push_back(strs[0]); }
void a12() { m[1] = m[2]; }
size_t a13() { auto &v = strs; v.push_back("a"); std::string_view s = v[0]; v.push_back("b"); return s.size(); } // expected-error {{'s' points into the global 'strs', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
size_t a14() { auto &v = strs; const std::string &s = v[0]; strs.push_back("b"); return s.size(); } // expected-error {{'s' points into the global 'strs', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void a15() { std::function<void()> f = [] { strs.clear(); }; const std::string &s = strs[0]; f(); take(s); } // expected-error {{'s' points into the global 'strs', which the call to the lambda may change [weavec-safe:stale-borrow]}}
} // namespace direct
namespace registry {
struct Reg { std::vector<std::string> v; void clear() { v.clear(); } static Reg &get() { thread_local Reg r; return r; } };
void clr() { Reg::get().clear(); }
void clr2() { auto &r = Reg::get(); r.clear(); }
void clr3() { Reg::get().v.clear(); }
static thread_local Reg gr;
void clr4() { gr.clear(); }
size_t b1() { const std::string &s = Reg::get().v[0]; clr(); return s.size(); } // expected-error {{'s' points into the global 'r', which the call to 'clr' may change [weavec-safe:stale-borrow]}}
size_t b2() { const std::string &s = Reg::get().v[0]; clr2(); return s.size(); } // expected-error {{'s' points into the global 'r', which the call to 'clr2' may change [weavec-safe:stale-borrow]}}
size_t b3() { const std::string &s = Reg::get().v[0]; clr3(); return s.size(); } // expected-error {{'s' points into the global 'r', which the call to 'clr3' may change [weavec-safe:stale-borrow]}}
size_t b4() { const std::string &s = gr.v[0]; clr4(); return s.size(); } // expected-error {{'s' points into the global 'gr', which the call to 'clr4' may change [weavec-safe:stale-borrow]}}
size_t b5() { const std::string &s = gr.v[0]; clr3(); return s.size(); }
} // namespace registry
namespace parts {
struct Reg { std::vector<std::string> v; void clear() { v.clear(); } static Reg &get() { thread_local Reg r; return r; } };
size_t t1(const std::string &s) { Reg::get().clear(); return s.size(); }
size_t t2(const std::string &s) { Reg::get().v.clear(); return s.size(); }
static thread_local Reg gr;
size_t t3(const std::string &s) { gr.clear(); return s.size(); }
size_t t4(const std::string &s) { gr.v.clear(); return s.size(); }
size_t b1() { return t1(Reg::get().v[0]); } // expected-error {{'t1' may change the global 'r', which 'Reg::get().v[0]' points into [weavec-safe:call-alias]}}
size_t b2() { return t2(Reg::get().v[0]); } // expected-error {{'t2' may change the global 'r', which 'Reg::get().v[0]' points into [weavec-safe:call-alias]}}
size_t b3() { return t3(gr.v[0]); } // expected-error {{'t3' may change the global 'gr', which 'gr.v[0]' points into [weavec-safe:call-alias]}}
size_t b4() { return t4(gr.v[0]); } // expected-error {{'t4' may change the global 'gr', which 'gr.v[0]' points into [weavec-safe:call-alias]}}
size_t b5() { const std::string &s = Reg::get().v[0]; return t1(s); } // expected-error {{'t1' may change the global 'r', which 's' points into [weavec-safe:call-alias]}}
} // namespace parts
