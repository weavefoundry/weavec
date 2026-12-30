// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 197: two elements of one container may be the same
// one: a function that is given both is checked as if they were.
#include <map>
#include <memory>
#include <string>
#include <vector>
struct N { int v = 0; std::string name; std::vector<std::string> list; std::unique_ptr<N> next; std::vector<N> kids; };
static void swapNames(N &a, N &b) { std::swap(a.name, b.name); }
static void moveAll(N &a, N &b) { for (auto &x : a.list) b.list.push_back(x); }
static void add(N &a, N &b) { a.v += b.v; b.v = 0; }
static int late(N &a, N &b) { const std::string &s = a.list[0]; b.list.clear(); return s[0]; }
static int early(N &a, N &b) { const int c = a.list[0][0]; b.list.clear(); return c; }
static int own(std::unique_ptr<N> &a, std::unique_ptr<N> &b) { if (!a || !b) return 0; N &n = *a; auto x = std::move(b); b = nullptr; x.reset(); return n.v; }
static int own2(std::unique_ptr<N> &a, std::unique_ptr<N> &b) { if (!a || !b) return 0; auto x = std::move(b); b = std::make_unique<N>(); return a->v; }
static int own3(std::unique_ptr<N> &a, std::unique_ptr<N> &b) { if (!a || !b) return 0; N &n = *a; b = std::make_unique<N>(); return n.v; }
static void copy(N &a, const N &b) { a.name = b.name; a.list = b.list; }
static void append(N &a, const N &b) { for (const auto &x : b.list) a.list.push_back(x); }
static void adopt(N &a, const N &b) { a.kids.push_back(N{}); a.v = b.v; }
static void adopt2(N &a, const N &b) { a.kids.push_back(N{}); a.kids.push_back(N{}); a.v = (int)b.name.size(); }
void t1(std::vector<N> &v, std::size_t i, std::size_t j) { swapNames(v[i], v[j]); }
void t2(std::vector<N> &v, std::size_t i, std::size_t j) { moveAll(v[i], v[j]); } // expected-error {{'v[i]', which 'moveAll' may change, may be 'v[j]' [weavec-safe:call-alias]}}
void t3(std::vector<N> &v, std::size_t i, std::size_t j) { add(v[i], v[j]); }
int t4(std::vector<N> &v, std::size_t i, std::size_t j) { return late(v[i], v[j]); } // expected-error {{'v[i]', which 'late' may change, may be 'v[j]' [weavec-safe:call-alias]}}
int t5(std::vector<N> &v, std::size_t i, std::size_t j) { return early(v[i], v[j]); }
int t6(std::vector<std::unique_ptr<N>> &v, std::size_t i, std::size_t j) { return own(v[i], v[j]); } // expected-error {{'v[i]', which 'own' may change, may be 'v[j]' [weavec-safe:call-alias]}}
int t7(std::vector<std::unique_ptr<N>> &v, std::size_t i, std::size_t j) { return own2(v[i], v[j]); }
int t8(std::vector<std::unique_ptr<N>> &v, std::size_t i, std::size_t j) { return own3(v[i], v[j]); } // expected-error {{'v[i]', which 'own3' may change, may be 'v[j]' [weavec-safe:call-alias]}}
void t9(std::vector<N> &v, std::size_t i, std::size_t j) { copy(v[i], v[j]); }
void u1(std::vector<N> &v, std::size_t i, std::size_t j) { append(v[i], v[j]); } // expected-error {{'v[i]', which 'append' may change, may be 'v[j]' [weavec-safe:call-alias]}}
void u2(N &n) { if (!n.kids.empty()) adopt(n, n.kids[0]); } // expected-error {{'n.kids[0]' points into 'n', which 'adopt' may change [weavec-safe:call-alias]}}
void u3(N &n) { if (!n.kids.empty()) adopt2(n, n.kids[0]); } // expected-error {{'n.kids[0]' points into 'n', which 'adopt2' may change [weavec-safe:call-alias]}}
void u4(std::vector<N> &v, std::size_t i, std::size_t j) { adopt2(v[i], v[j]); }
void u5(std::vector<N> &v, std::size_t i) { if (!v[0].kids.empty()) adopt2(v[i], v[0].kids[0]); } // expected-error {{'v[0].kids[0]' points into 'v', which 'adopt2' may change through 'v[i]' [weavec-safe:call-alias]}}
void u6(N &n) { if (n.next) adopt2(n, *n.next); }
