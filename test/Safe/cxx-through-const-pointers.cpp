// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 196: what a container of pointers to const leads to, a
// change of the container leaves; one with a mutable owner may change.
#include <weavec.h>
#include <string_view>
#include <vector>
#include <string>
#include <map>
struct Value { std::string s; std::vector<Value> list; };
using Object = std::map<std::string, Value>;
const Value *look(const std::vector<const Object *> &scopes, const std::string &name);
const std::vector<Value> *looks(const std::vector<const Object *> &scopes, const std::string &name);
void change(std::vector<const Object *> &scopes);
int a1(std::vector<const Object *> &scopes) { const Value *v = look(scopes, "a"); const Value &e = v->list[0]; change(scopes); return (int)e.s.size(); }
int a2(std::vector<const Object *> &scopes) { const Value *v = look(scopes, "a"); auto i = v->list.begin(); change(scopes); return i == v->list.end(); }
int a3(std::vector<const Object *> &scopes) { const Value *v = look(scopes, "a"); const std::string &e = v->s; change(scopes); return (int)e.size(); }
int a4(std::vector<const Object *> &scopes) { const std::vector<Value> *v = looks(scopes, "a"); const Value &e = (*v)[0]; change(scopes); return (int)e.s.size(); }
int a5(std::vector<const Object *> &scopes) { const Value *v = look(scopes, "a"); const char *e = v->s.data(); change(scopes); return e[0]; }
int a6(std::vector<const Object *> &scopes) { const Value *v = look(scopes, "a"); const Value *e = v->list.data(); change(scopes); return (int)e->s.size(); }
int a7(std::vector<const Object *> &scopes) { const Value *v = look(scopes, "a"); for (const Value &e : v->list) change(scopes); return 0; }
int a8(std::vector<const Object *> &scopes) { const Value *v = look(scopes, "a"); const Value *e = &v->list[0]; scopes.clear(); return (int)e->s.size(); }
struct Cached { mutable std::vector<int> cache; std::vector<int> v; const std::vector<int> &all() const; };
const Cached *pick(const std::vector<const Cached *> &c);
void uses(std::vector<const Cached *> &c);
int b1(std::vector<const Cached *> &c) { const Cached *p = pick(c); const int &i = p->all()[0]; uses(c); return i; } // expected-error {{'i' was taken from 'c' before the call to 'uses', which may change what 'c' owns [weavec-safe:stale-borrow]}}
int b2(std::vector<Value *> &c) { const std::string &s = c[0]->s; void chg(std::vector<Value *> &); chg(c); return (int)s.size(); }
Value *first(std::vector<Value *> &c);
void chg2(std::vector<Value *> &c);
int b3(std::vector<Value *> &c) { const Value &s = first(c)->list[0]; chg2(c); return (int)s.s.size(); } // expected-error {{'s' was taken from 'c' before the call to 'chg2', which may change what 'c' owns [weavec-safe:stale-borrow]}}
struct Cur { const Value *at; const Value *end; };
void step(Cur &c);
int b4(Cur &c) { const Value &v = c.at->list[0]; step(c); return (int)v.s.size(); }
int b5(Value &root) { Cur c{root.list.data(), root.list.data() + root.list.size()}; const Value &v = c.at->list[0]; step(c); return (int)v.s.size(); }
int b6(Value &root) { std::vector<const Value *> w{&root}; while (!w.empty()) { const Value *v = w.back(); w.pop_back(); for (const Value &e : v->list) w.push_back(&e); } return 0; }
void more(std::vector<const Value *> &w, int);
int b7(Value &root) { std::vector<const Value *> w{&root}; const Value *v = w.back(); for (const Value &e : v->list) { more(w, (int)e.s.size()); } return 0; }
void grow(std::vector<const Value *> &w, Value &root);
int b8(Value &root) { std::vector<const Value *> w{&root}; const Value *v = w.back(); for (const Value &e : v->list) { grow(w, root); (void)e; } return 0; } // expected-error {{the loop over 'v->list' continues after the call to 'grow', which may change what 'root' owns [weavec-safe:stale-borrow]}} // expected-error {{'e' was taken from 'root' before the call to 'grow', which may change what 'root' owns [weavec-safe:stale-borrow]}}
int b9(std::vector<const Value *> &w) { const Value *const &p = w[0]; more(w, 1); return (int)p->s.size(); } // expected-error {{'p' was taken from 'w' before the call to 'more', which may change what 'w' owns [weavec-safe:stale-borrow]}}
struct Doc { std::string source; std::string_view title; };
void edit(Doc &d);
Doc *look(std::vector<Doc *> &v);
int d1(std::vector<Doc *> &v) { Doc *d = look(v); const char *s = d->source.data(); edit(*d); return s[0]; } // expected-error {{'s' was taken from 'v' before the call to 'edit', which may change what 'v' owns [weavec-safe:stale-borrow]}}
int d2(Doc &d) { const char *s = d.source.data(); edit(d); return s[0]; } // expected-error {{'s' was taken from 'd' before the call to 'edit', which may change what 'd' owns [weavec-safe:stale-borrow]}}
class Walk { std::vector<const Object *> scopes_; const Value *look_(const std::string &n) const { return look(scopes_, n); }
  void push(const Object *WEAVEC_ESCAPES o);
public: int go() { const Value *v = look(scopes_, "x"); int n = 0; for (const Value &e : v->list) { change(scopes_); n += (int)e.s.size(); } return n; }
  int go2() { const Value *v = look_("x"); int n = 0; for (const Value &e : v->list) { change(scopes_); n += (int)e.s.size(); } return n; } };
struct Memo { mutable std::vector<int> cache; void fill() const; };
const Memo *pick2(const std::vector<const Memo *> &c);
const int *spot(const std::vector<const Memo *> &c);
void uses2(std::vector<const Memo *> &c);
void uses1(const Memo *c);
int m1(std::vector<const Memo *> &c) { const Memo *p = pick2(c); const int &i = p->cache[0]; uses2(c); return i; } // expected-error {{'i' was taken from 'c' before the call to 'uses2', which may change what 'c' owns [weavec-safe:stale-borrow]}}
int m2(std::vector<const Memo *> &c) { const Memo *p = pick2(c); const int &i = p->cache[0]; p->fill(); return i; } // expected-error {{'i' points into 'c', which 'fill' may have changed [weavec-safe:stale-borrow]}}
int m3(std::vector<const Memo *> &c) { const int *i = spot(c); uses2(c); return *i; } // expected-error {{'i' points into 'c', which the call to 'uses2' may reach through 'c' [weavec-safe:stale-borrow]}}
int m4(const Memo *c) { const int &i = c->cache[0]; uses1(c); return i; } // expected-error {{'i' was taken from 'c' before the call to 'uses1', which may change what 'c' owns [weavec-safe:stale-borrow]}}
int m5(std::vector<const Memo *> c) { const int &i = c[0]->cache[0]; uses2(c); return i; } // expected-error {{'i' points into 'c', which the call to 'uses2' may reach through 'c' [weavec-safe:stale-borrow]}}
