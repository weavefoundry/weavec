// RFC 0053, amendment 272: a callback that copies what it is given into a
// string that a pointer names keeps nothing of it.
//
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
using Found = std::function<void(std::string_view value)>;
void Find(std::string_view key, const Found &found);
void a1(std::string_view key, std::string *value) {
  Find(key, [&](std::string_view v) { value->assign(v); });
}
void a2(std::string_view key, std::string *value) {
  Find(key, [&](std::string_view v) { *value = v; });
}
void a3(std::string_view key, std::string *value) {
  Find(key, [value](std::string_view v) { value->append(v); });
}
void a4(std::string_view key, std::string_view *value) {
  // expected-error@+1 {{the lambda keeps what 'Find' gives it in 'value', and 'Find' may end it before it returns [weavec-safe:escape]}}
  Find(key, [&](std::string_view v) { *value = v; });
}
void a5(std::string_view key, std::vector<std::string> *value) {
  Find(key, [&](std::string_view v) { value->emplace_back(v); });
}
void a6(std::string_view key, std::vector<std::string_view> *value) {
  // expected-error@+1 {{the lambda keeps what 'Find' gives it in 'value', and 'Find' may end it before it returns [weavec-safe:escape]}}
  Find(key, [&](std::string_view v) { value->emplace_back(v); });
}
void a7(std::string_view key, std::map<std::string, int> *value) {
  Find(key, [&](std::string_view v) { (*value)[std::string(v)]++; });
}
struct Out {
  std::string s;
  int n;
};
void a8(std::string_view key, Out *value) {
  Find(key, [&](std::string_view v) {
    value->s = v;
    value->n++;
  });
}
struct OutV {
  std::string_view s;
  int n;
};
void a9(std::string_view key, OutV *value) {
  // expected-error@+1 {{the lambda keeps what 'Find' gives it in 'value', and 'Find' may end it before it returns [weavec-safe:escape]}}
  Find(key, [&](std::string_view v) {
    value->s = v;
    value->n++;
  });
}
void a10(std::string_view key, std::string *value, bool *found) {
  auto f = [&](std::string_view v) {
    value->assign(v.data(), v.size());
    *found = true;
  };
  Find(key, f);
}
