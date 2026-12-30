// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 204: the body of a lambda ends a borrow that the lambda
// captured, and uses it after that.
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
using SV = std::string_view;
namespace a {
void a(std::string &t) { SV x = t; auto f = [x, &t] { t.clear(); return x.size(); }; f(); } // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void b(std::string &t) { SV x = t; auto f = [&x, &t] { t.clear(); return x.size(); }; f(); } // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void c(std::string &t) { auto f = [x = SV(t), &t] { t.clear(); return x.size(); }; f(); } // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void d(std::string &t) { SV x = t; auto f = [y = x, &t] { t.clear(); return y.size(); }; f(); } // expected-error {{'y' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void e() { std::string t = "a"; SV x = t; auto f = [x, &t] { t.clear(); return x.size(); }; f(); } // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void g() { std::string t = "a"; auto f = [x = SV(t), &t] { t.clear(); return x.size(); }; f(); } // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void h(std::vector<int> &v) { int &x = v[0]; auto f = [&x, &v] { v.clear(); return x; }; f(); } // expected-error {{'x' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void i(std::vector<int> &v) { int *x = &v[0]; auto f = [x, &v] { v.clear(); return *x; }; f(); } // expected-error {{'x' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void j(std::vector<int> &v) { auto f = [&x = v[0], &v] { v.clear(); return x; }; f(); } // expected-error {{'x' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void k(std::vector<int> &v) { auto f = [x = &v[0], &v] { v.clear(); return *x; }; f(); } // expected-error {{'x' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void l(std::vector<int> &v) { auto f = [x = v.begin(), &v] { v.clear(); return *x; }; f(); } // expected-error {{'x' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void m(std::string &t) { SV x = t; auto f = [x, &t] { auto n = x.size(); t.clear(); return n; }; f(); }
void n(std::string &t) { SV x = t; auto f = [x, &t] { auto n = x.size(); t.clear(); return n; }; f(); f(); } // expected-error {{'f' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
void o(std::string &t) { auto f = [x = SV(t), &t] { auto n = x.size(); t.clear(); return n; }; f(); f(); } // expected-error {{'f' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
void p(std::string &t) { auto f = [x = SV(t), &t] { auto n = x.size(); t.clear(); return n; }; f(); }
void q(std::string &t, const std::function<void(std::function<std::size_t()>)> &w) { auto f = [x = SV(t), &t] { auto n = x.size(); t.clear(); return n; }; w(f); } // expected-error {{'x' was taken from 't', which the lambda changes each time that 'operator()' calls it [weavec-safe:stale-borrow]}}
}
template <class F> void run(F f) { f(); }
template <class T> void use(const T &) {}
void f27(std::string &t) { SV x = t; auto f = [&] { t.clear(); use(x.size()); }; f(); } // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void f32(std::string &t) { SV x = t; std::function<void()> f = [&] { use(x.size()); t.clear(); }; f(); }
void f64(std::string t) { SV x = t; auto f = [&x, &t] { for (int i = 0; i < 2; ++i) { use(x.size()); t.clear(); } }; f(); } // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void f74(std::string t) { SV x = t; auto f = [&] { auto g = [&] { use(x.size()); t.clear(); }; g(); }; f(); }
struct C88 { std::string t; void f() { SV x = t; auto f = [x, this] { for (int i = 0; i < 2; ++i) { use(x.size()); t.clear(); } }; f(); } }; // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void f132(std::vector<int> &t) { int &x = t[0]; [&x, &t] { use(x); t.push_back(1); }(); }
void f135(std::vector<int> &t) { int &x = t[0]; run([&x, &t] { t.push_back(1); use(x); }); } // expected-error {{'x' points into 't', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
struct C200 { std::vector<int> t; void f() { int &x = t[0]; auto f = [&x, this] { auto g = [&] { use(x); t.push_back(1); }; g(); }; f(); } };
void f268(std::vector<int> t) { int *x = &t[0]; auto f = [x, &t] { use(*x); t.clear(); }; f(); }
void f275(std::vector<int> t) { int *x = &t[0]; auto f = [x, &t] { auto g = [&] { t.clear(); use(*x); }; g(); }; f(); } // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void f279(std::vector<int> t) { int *x = &t[0]; auto f = [y = x, &t] { t.clear(); use(*y); }; f(); } // expected-error {{'y' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct C309 { std::vector<int> t; void f() { int *x = &t[0]; std::function<void()> f = [x, this] { t.clear(); use(*x); }; f(); } }; // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct C311 { std::vector<int> t; void f() { int *x = &t[0]; run([x, this] { t.clear(); use(*x); }); } }; // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct C327 { std::vector<int> t; void f() { int *x = &t[0]; auto f = [&x, this] { auto g = [&] { t.clear(); use(*x); }; g(); }; f(); } }; // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void f393(std::vector<int> t) { auto x = t.begin(); auto f = [y = x, &t] { t.push_back(1); use(*y); }; f(); } // expected-error {{'y' points into 't', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
struct C445 { std::vector<int> t; void f() { auto x = t.begin(); auto f = [&] { t.push_back(1); use(*x); }; f(); } }; // expected-error {{'x' points into 't', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void f475(std::vector<int> &t) { std::span<int> x(t); std::function<void()> f = [&x, &t] { t.push_back(1); use(x[0]); }; f(); } // expected-error {{'x' points into 't', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void f480(std::vector<int> &t) { std::span<int> x(t); auto f = [&x, &t] { auto g = [&] { use(x[0]); t.push_back(1); }; g(); }; f(); }
void f488(std::vector<int> &t) { std::span<int> x(t); std::function<void()> f = [&] { use(x[0]); t.push_back(1); }; f(); }
void f529(std::vector<int> t) { std::span<int> x(t); auto f = [&] { auto g = [&] { t.push_back(1); use(x[0]); }; g(); }; f(); } // expected-error {{'x' points into 't', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void f532(std::vector<int> t) { std::span<int> x(t); auto f = [&] { for (int i = 0; i < 2; ++i) { use(x[0]); t.push_back(1); } }; f(); } // expected-error {{'x' points into 't', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
struct C552 { std::vector<int> t; void f() { std::span<int> x(t); std::function<void()> f = [&x, this] { use(x[0]); t.push_back(1); }; f(); } };
void f617(std::unique_ptr<int> t) { int &x = *t; auto f = [&x, &t] { auto g = [&] { t.reset(); use(x); }; g(); }; f(); } // expected-error {{'x' points into 't', which 'reset' may have changed [weavec-safe:stale-borrow]}}
void f719(std::map<int, std::string> &t) { const std::string &x = t.at(1); auto f = [&] { auto g = [&] { t.clear(); use(x.size()); }; g(); }; f(); } // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void f749(std::map<int, std::string> t) { const std::string &x = t.at(1); auto f = [&] { t.clear(); use(x.size()); }; f(); } // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void f758(std::map<int, std::string> t) { const std::string &x = t.at(1); auto f = [&] { auto g = [&] { use(x.size()); t.clear(); }; g(); }; f(); }
struct C791 { std::map<int, std::string> t; void f() { const std::string &x = t.at(1); std::function<void()> f = [&] { t.clear(); use(x.size()); }; f(); } }; // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct C794 { std::map<int, std::string> t; void f() { const std::string &x = t.at(1); run([&] { use(x.size()); t.clear(); }); } };
void f799(std::optional<std::string> &t) { std::string &x = *t; auto f = [&x, &t] { t.reset(); use(x.size()); }; f(); } // expected-error {{'x' points into 't', which 'reset' may have changed [weavec-safe:stale-borrow]}}
void f809(std::optional<std::string> &t) { std::string &x = *t; auto f = [&x, &t](bool b) { if (b) t.reset(); use(x.size()); }; f(true); } // expected-error {{'x' points into 't', which 'reset' may have changed [weavec-safe:stale-borrow]}}
void f814(std::optional<std::string> &t) { std::string &x = *t; auto f = [&x, &t] { use(x.size()); t.reset(); }; f(); }
void f863(std::optional<std::string> t) { std::string &x = *t; auto f = [&] { t.reset(); use(x.size()); }; f(); } // expected-error {{'x' points into 't', which 'reset' may have changed [weavec-safe:stale-borrow]}}
struct C875 { std::optional<std::string> t; void f() { std::string &x = *t; auto f = [&x, this] { t.reset(); use(x.size()); }; f(); } }; // expected-error {{'x' points into 't', which 'reset' may have changed [weavec-safe:stale-borrow]}}
struct C894 { std::optional<std::string> t; void f() { std::string &x = *t; std::function<void()> f = [&x, this] { use(x.size()); t.reset(); }; f(); } };
struct C911 { std::optional<std::string> t; void f() { std::string &x = *t; auto f = [&](bool b) { if (b) t.reset(); use(x.size()); }; f(true); } }; // expected-error {{'x' points into 't', which 'reset' may have changed [weavec-safe:stale-borrow]}}
void f961(std::vector<std::string> t) { SV x = t[0]; auto f = [x, &t](bool b) { if (b) t[0] += "a"; use(x.size()); }; f(true); } // expected-error {{'x' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
void f964(std::vector<std::string> t) { SV x = t[0]; auto f = [y = x, &t] { use(y.size()); t[0] += "a"; }; f(); }
void f969(std::vector<std::string> t) { SV x = t[0]; std::function<void()> f = [&x, &t] { t[0] += "a"; use(x.size()); }; f(); } // expected-error {{'x' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
void f971(std::vector<std::string> t) { SV x = t[0]; run([&x, &t] { t[0] += "a"; use(x.size()); }); } // expected-error {{'x' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
void f976(std::vector<std::string> t) { SV x = t[0]; auto f = [&x, &t] { for (int i = 0; i < 2; ++i) { use(x.size()); t[0] += "a"; } }; f(); } // expected-error {{'x' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
struct C1014 { std::vector<std::string> t; void f() { SV x = t[0]; auto f = [&x, this] { for (int i = 0; i < 2; ++i) { use(x.size()); t[0] += "a"; } }; f(); } }; // expected-error {{'x' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
void f1039(std::vector<std::string> &t) { std::vector<SV> x{t[0]}; auto f = [y = x, &t] { t.clear(); use(y[0].size()); }; f(); } // expected-error {{'y' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void f1072(std::vector<std::string> t) { std::vector<SV> x{t[0]}; run([x, &t] { use(x[0].size()); t.clear(); }); }
void f1094(std::vector<std::string> t) { std::vector<SV> x{t[0]}; [&] { use(x[0].size()); t.clear(); }(); }
struct C1108 { std::vector<std::string> t; void f() { std::vector<SV> x{t[0]}; std::function<void()> f = [x, this] { use(x[0].size()); t.clear(); }; f(); } };
struct C1115 { std::vector<std::string> t; void f() { std::vector<SV> x{t[0]}; auto f = [y = x, this] { t.clear(); use(y[0].size()); }; f(); } }; // expected-error {{'y' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct C1126 { std::vector<std::string> t; void f() { std::vector<SV> x{t[0]}; auto f = [&x, this] { auto g = [&] { use(x[0].size()); t.clear(); }; g(); }; f(); } };
struct C1129 { std::vector<std::string> t; void f() { std::vector<SV> x{t[0]}; auto f = [&] { t.clear(); use(x[0].size()); }; f(); } }; // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void f1176(std::string &t) { std::optional<SV> x = t; auto f = [&] { auto g = [&] { use(x->size()); t += "b"; }; g(); }; f(); }
void f1182(std::string t) { std::optional<SV> x = t; [x, &t] { use(x->size()); t += "b"; }(); }
void f1190(std::string t) { std::optional<SV> x = t; auto f = [x, &t] { for (int i = 0; i < 2; ++i) { use(x->size()); t += "b"; } }; f(); } // expected-error {{'x' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
void f1211(std::string t) { std::optional<SV> x = t; run([&] { t += "b"; use(x->size()); }); } // expected-error {{'x' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
void f1214(std::string t) { std::optional<SV> x = t; auto f = [&] { auto g = [&] { use(x->size()); t += "b"; }; g(); }; f(); }
struct C1219 { std::string t; void f() { std::optional<SV> x = t; [x, this] { t += "b"; use(x->size()); }(); } }; // expected-error {{'x' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
struct C1237 { std::string t; void f() { std::optional<SV> x = t; run([&x, this] { t += "b"; use(x->size()); }); } }; // expected-error {{'x' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
struct C1241 { std::string t; void f() { std::optional<SV> x = t; auto f = [&x, this](bool b) { if (b) t += "b"; use(x->size()); }; f(true); } }; // expected-error {{'x' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
void f1282(std::string &t) { std::pair<SV, int> x{t, 1}; auto f = [&] { use(x.first.size()); t += "b"; }; f(); }
void f1284(std::string &t) { std::pair<SV, int> x{t, 1}; [&] { use(x.first.size()); t += "b"; }(); }
void f1301(std::string t) { std::pair<SV, int> x{t, 1}; auto f = [x, &t] { auto g = [&] { t += "b"; use(x.first.size()); }; g(); }; f(); } // expected-error {{'x' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
void f1309(std::string t) { std::pair<SV, int> x{t, 1}; [&x, &t] { t += "b"; use(x.first.size()); }(); } // expected-error {{'x' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
