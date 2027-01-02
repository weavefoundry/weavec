// RUN: %weavec_cxx %cxx_threads -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// What a lambda gives a function of the program by value, a copy that borrows
// nothing, is kept nowhere (RFC 0053, amendment 251): not in an object with a
// thread or a `std::any` either.
#include <weavec.h>
#include <any>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>
struct Get { std::string key; }; struct Set { std::string key; std::string_view value; };
using Command = std::variant<Get, Set>;
template <class... T> struct Overloaded : T... { using T::operator()...; };
class Store { public: std::size_t put(std::string k, std::string v) { all.push_back(std::move(k) + v); return all.size(); } std::size_t get(std::string_view k) const { return k.size(); } void keep(std::any a) { last = std::move(a); } private: std::vector<std::string> all; std::any last; std::jthread worker; };
class Jobs { public: std::size_t put(std::string k, std::string v) { all.push_back(std::move(k) + v); return all.size(); } void view(std::string_view WEAVEC_ESCAPES v); private: std::vector<std::string> all; std::jthread worker; };
std::size_t run(Store &store, const Command &c) { return std::visit(Overloaded{[&](const Get &g) { return store.get(g.key) + store.put(g.key, g.key); }, [&](const Set &s) { return store.put(s.key, std::string(s.value)); }}, c); }
std::size_t run2(Jobs &store, const Command &c) { return std::visit(Overloaded{[&](const Get &g) { return store.put(g.key, g.key); }, [&](const Set &s) { return store.put(s.key, std::string(s.value)); }}, c); }
std::size_t run3(Store &store, const Command &c) { return std::visit(Overloaded{[&](const Get &) { return std::size_t(1); }, [&](const Set &s) { store.keep(s.value); return std::size_t(0); }}, c); } // expected-error {{what 'keep' keeps would keep a borrow of the parameter 's.value', which is lent for the call only [weavec-safe:escape]}}
std::size_t run4(Store &store, const Command &c) { return std::visit(Overloaded{[&](const Get &g) { store.keep(g.key); return std::size_t(1); }, [&](const Set &) { return std::size_t(0); }}, c); }
