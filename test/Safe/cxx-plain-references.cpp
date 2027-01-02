// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 184: a pointer or a reference to a struct that holds
// pointers itself (`struct Node { Node *next; }`) is no iterator: what ends
// only the iterators of a container leaves it.
#include <algorithm>
#include <deque>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace p {
struct N { int v = 0; N *next = nullptr; std::vector<N *> kids; std::string_view name; std::map<int, N *> by; std::unique_ptr<N> own; std::optional<int> o; };
using It = std::deque<int>::iterator; using Uit = std::unordered_map<int, int>::iterator;
int a1() { std::deque<N> all; all.push_back(N{}); N *a = &all.back(); all.push_back(N{}); return a->v; }
int a2() { std::deque<N> all; all.push_back(N{}); N &a = all.back(); a.kids.push_back(&a); all.push_front(N{}); return a.v; }
int a3() { std::unordered_map<int, N> all; N *a = &all[1]; all[2].v = 3; return a->v; }
int a4() { std::unordered_map<int, N> all; std::vector<N *> v; v.push_back(&all[1]); all[2].v = 3; v.push_back(&all[3]); return v[0]->v; }
int a5() { std::unordered_map<std::string, N> all; std::map<int, N *> v; v[1] = &all["a"]; all["b"].v = 3; return v[1]->v; }
int a6() { std::unordered_map<std::string, N> all; std::vector<std::pair<int, N *>> v; v.emplace_back(1, &all["a"]); all["b"].v = 3; return v[0].second->v; }
int b1() { std::deque<int> d{1}; It it = d.begin(); d.push_back(2); return *it; } // expected-error {{'it' points into 'd', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b2() { std::deque<int> d{1}; std::vector<It> v{d.begin()}; d.push_back(2); return *v[0]; } // expected-error {{'v' points into 'd', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b3() { std::deque<int> d{1}; struct C { It at; }; C c{d.begin()}; d.push_back(2); return *c.at; } // expected-error {{'c' points into 'd', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b4() { std::deque<int> d{1}; struct C { It at; int *p; }; C c{d.begin(), nullptr}; C &r = c; d.push_back(2); return *r.at; } // expected-error {{'r' points into 'd', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b5() { std::unordered_map<int, int> d{{1, 2}}; std::map<int, Uit> v; v.emplace(1, d.begin()); d[4] = 2; return v.begin()->second->second; } // expected-error {{'v' points into 'd', which 'operator[]' may have changed [weavec-safe:stale-borrow]}}
int b6() { std::deque<int> d{1}; std::optional<It> v = d.begin(); d.push_back(2); return **v; } // expected-error {{'v' points into 'd', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b7() { std::deque<int> d{1}; auto v = std::make_unique<It>(d.begin()); d.push_back(2); return **v; } // expected-error {{'v' points into 'd', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b8() { std::deque<int> d{1}; It it = d.begin(); std::vector<It *> v{&it}; d.push_back(2); return **v[0]; } // expected-error {{'v' points into 'd', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b9() { std::deque<int> d{1}; It it = d.begin(); It *p = &it; d.push_back(2); return **p; } // expected-error {{'p' points into 'd', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int c1() { std::vector<N> all; all.push_back(N{}); N *a = &all.back(); all.push_back(N{}); return a->v; } // expected-error {{'a' points into 'all', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int c2() { std::deque<N> all; all.push_back(N{}); N *a = &all.back(); all.pop_back(); return a->v; } // expected-error {{'a' points into 'all', which 'pop_back' may have changed [weavec-safe:stale-borrow]}}
int d1() { std::list<int> o{2, 1}; int &b = o.front(); auto it = o.begin(); o.sort(); o.reverse(); o.sort([](int x, int y) { return x > y; }); return b + *it; }
int d2() { std::list<int> o{2, 1}; int &b = o.front(); o.remove(2); return b; } // expected-error {{'b' points into 'o', which 'remove' may have changed [weavec-safe:stale-borrow]}}
int d3() { std::list<int> o{2, 1}; int &b = o.front(); o.unique(); return b; } // expected-error {{'b' points into 'o', which 'unique' may have changed [weavec-safe:stale-borrow]}}
int d4() { std::list<int> o{2, 1}; int &b = o.front(); o.sort([&](int x, int y) { o.clear(); return x > y; }); return b; } // expected-error {{the lambda may change 'o', which is passed with it [weavec-safe:call-alias]}} // expected-error {{'b' was taken from 'o' before the call to 'sort', which may call the lambda, which changes 'o' [weavec-safe:stale-borrow]}}
int d5() { std::vector<int> o{2, 1}; auto b = o.begin(); std::sort(o.begin(), o.end()); return *b; }
}
