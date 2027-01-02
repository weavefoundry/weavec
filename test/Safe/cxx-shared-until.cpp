// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0047 amendment 26: what std::make_shared made is the function's own until
// something else may hold it, on each path.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <weavec.h>
struct Env { std::map<std::string, std::string> vars; std::shared_ptr<Env> up; int n = 0; };
int eval(const std::shared_ptr<Env> &e);
void put(std::shared_ptr<Env> e);
using E = std::shared_ptr<Env>;
int a1(const E &up, int n) { auto env = std::make_shared<Env>(); env->up = up; if (n < 0) return 0; for (int i = 0; i < n; ++i) env->vars["x"] = std::to_string(eval(up)); return eval(env); }
int a2(const E &up) { auto env = std::make_shared<Env>(); env->up = up; int r = eval(env); env->vars.clear(); return r; } // expected-error {{'env->vars' is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
int a3(const E &up, int n) { int s = 0; for (int i = 0; i < n; ++i) { auto env = std::make_shared<Env>(); env->up = up; env->vars["i"] = "x"; s += eval(env); } return s; }
int a4(const E &up, int n) { int s = 0; auto env = std::make_shared<Env>(); for (int i = 0; i < n; ++i) { env->up = up; s += eval(env); } return s; } // expected-error {{'env->up' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
int a5(const E &up, bool b) { auto env = std::make_shared<Env>(); if (b) put(env); env->up = up; return 0; } // expected-error {{'env->up' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
int a6(const E &up, bool b) { auto env = std::make_shared<Env>(); if (b) { put(env); return 1; } env->up = up; return 0; }
int a7(const E &up) { auto env = std::make_shared<Env>(); auto other = env; env->up = up; return other->n; } // expected-error {{'env->up' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
int a8(const E &up) { auto env = std::make_shared<Env>(); std::weak_ptr<Env> w = env; env->up = up; return w.expired(); } // expected-error {{'env->up' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
int a9(const E &up) { auto env = std::make_shared<Env>(); auto f = [env] { return env->n; }; env->up = up; return f(); } // expected-error {{'env->up' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
int b1(const E &up) { auto env = std::make_shared<Env>(); env->up = up; auto f = [env] { return env->n; }; return f(); }
int b2(const E &up) { auto env = std::make_shared<Env>(); auto &v = env->vars; v["x"] = "y"; put(env); v.clear(); return 0; } // expected-error {{'v' is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
int b3(const E &up) { auto env = std::make_shared<Env>(); auto &v = env->vars; v["x"] = "y"; put(env); return 0; }
int b4(const E &up, int n) { auto env = std::make_shared<Env>(); again: env->up = up; if (n-- > 0) { put(env); goto again; } return 0; } // expected-error {{'goto' is not followed by the rules [weavec-safe:not-modeled]}} // expected-error {{'env->up' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
int b5(const E &up, int n) { std::vector<E> all; while (n-- > 0) { auto env = std::make_shared<Env>(); env->up = up; env->vars["a"] = "b"; all.push_back(env); } return int(all.size()); }
int b6(const E &up, int n) { std::vector<E> all; while (n-- > 0) { auto env = std::make_shared<Env>(); all.push_back(env); env->up = up; } return int(all.size()); } // expected-error {{'env->up' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
int b7(const E &up) { auto env = std::make_shared<Env>(); try { put(env); } catch (...) { env->up = up; } return 0; } // expected-error {{'env->up' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
int b8(const E &up) { auto env = std::make_shared<Env>(); env->vars[std::to_string(eval(env))] = "x"; return 0; } // expected-error {{'env->vars' is reached through a 'std::shared_ptr', and 'operator[]' may change what it owns [weavec-safe:owner-path]}} // expected-error {{'env->vars[std::to_string(eval(env))]' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
int b9(const E &up) { auto env = std::make_shared<Env>(); E &r = env; put(r); env->up = up; return 0; } // expected-error {{'env->up' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
int c1(const E &up) { auto env = std::make_shared<Env>(); auto *p = &env; put(*p); env->up = up; return 0; } // expected-error {{'env->up' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
int c2(const E &up) { auto env = std::make_shared<Env>(); auto set = [&] { env->vars.clear(); }; put(env); set(); return 0; } // expected-error {{'env->vars' is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
int c3(const E &up) { auto env = std::make_shared<Env>(); auto pub = [&] { put(env); }; pub(); env->up = up; return 0; } // expected-error {{'env->up' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
int c4(const E &up) { auto env = std::make_shared<Env>(); env->up = up; put(std::move(env)); return 0; }
struct T : std::enable_shared_from_this<T> { std::string s; void go(std::vector<std::shared_ptr<T>> &v) { v.push_back(shared_from_this()); } };
int c5(std::vector<std::shared_ptr<T>> &v) { auto t = std::make_shared<T>(); t->go(v); t->s = "x"; return 0; } // expected-error {{'t->s' is reached through a 'std::shared_ptr', and 'operator=' may change what it owns [weavec-safe:owner-path]}}
