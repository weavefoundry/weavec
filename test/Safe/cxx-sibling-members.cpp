// RFC 0053 amendments 121 and 122: an assignment that the compiler wrote
// reaches nothing through what it copies, and a container that changes is not
// what the pointers in a member beside it lead to.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <map>
#include <string>
#include <variant>
#include <vector>
#include <weavec.h>

struct Defs {
  std::map<std::string, double *> vars;
  std::vector<double *> used;
  std::vector<std::string> texts;
};
std::size_t adds(Defs &d) {
  auto it = d.vars.begin();
  d.used.push_back(it->second);
  return it->first.size();
}
std::size_t clears(Defs &d) {
  const std::string &name = d.vars.begin()->first;
  d.used.clear();
  return name.size();
}
std::size_t loops(Defs &d) {
  for (auto &[name, value] : d.vars)
    d.used.push_back(value);
  return d.used.size();
}
std::size_t same(Defs &d) {
  auto it = d.vars.begin();
  d.vars.clear();
  return it->first.size(); // expected-error {{'it' points into 'd.vars', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t whole(Defs &d) {
  auto it = d.vars.begin();
  d = Defs();
  return it->first.size(); // expected-error {{'it' points into 'd', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

struct Callback {
  std::variant<double (*)(double), double (*)(double, double)> run;
  void *user = nullptr;
};
struct Token {
  Callback cb;
  std::string text;
};
std::size_t assigns(std::vector<Token> &tokens, const Callback &c) {
  Token t;
  const std::string &text = t.text;
  t.cb = c;
  tokens.push_back(t);
  return text.size();
}
