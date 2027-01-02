// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 191: a lookup that returns a part of its object, or an
// empty view, returns nothing of its key.
#include <algorithm>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>
using M = std::map<std::string, std::optional<std::string>, std::less<>>;
struct S1 {
  M mem; std::vector<std::vector<std::pair<std::string, std::optional<std::string>>>> runs;
  static std::optional<std::string_view> view(const std::optional<std::string> &v) { if (v) return *v; return std::nullopt; }
  std::optional<std::string_view> g1(std::string_view k) const { if (auto it = mem.find(k); it != mem.end()) return view(it->second); return std::nullopt; }
  std::optional<std::string_view> g2(std::string_view k) const { if (auto it = mem.find(k); it != mem.end()) return *it->second; return std::nullopt; }
  std::optional<std::string_view> g3(std::string_view k) const { for (const auto &r : runs) for (const auto &e : r) if (e.first == k) return view(e.second); return std::nullopt; }
  std::optional<std::string_view> g4(std::string_view k) const { for (const auto &r : runs | std::views::reverse) for (const auto &e : r) if (e.first == k) return view(e.second); return std::nullopt; }
  std::optional<std::string_view> g5(std::string_view k) const { for (const auto &r : runs) { auto it = std::ranges::lower_bound(r, k, {}, [](const auto &e) -> std::string_view { return e.first; }); if (it != r.end() && it->first == k) return view(it->second); } return std::nullopt; }
  std::optional<std::string_view> g6(std::string_view k) const { return k; }
  std::optional<std::string_view> g7(std::string_view k) const { for (const auto &r : runs) for (const auto &e : r) if (e.first == k) return k; return std::nullopt; }
};
std::string n(int);
int f1(const S1 &s) { auto v = s.g1("k" + n(1)); return int(v->size()); }
int f2(const S1 &s) { auto v = s.g2("k" + n(1)); return int(v->size()); }
int f3(const S1 &s) { auto v = s.g3("k" + n(1)); return int(v->size()); }
int f4(const S1 &s) { auto v = s.g4("k" + n(1)); return int(v->size()); }
int f5(const S1 &s) { auto v = s.g5("k" + n(1)); return int(v->size()); }
int f6(const S1 &s) { auto v = s.g6("k" + n(1)); return int(v->size()); } // expected-error {{'v' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
int f7(const S1 &s) { auto v = s.g7("k" + n(1)); return int(v->size()); } // expected-error {{'v' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}

namespace plain {
std::string n(int);
struct S1 {
  std::map<std::string, std::string, std::less<>> mem; std::vector<std::string> all;
  std::string_view a(std::string_view k) const { for (const auto &r : all) if (r == k) return r; return {}; }
  std::string_view b(std::string_view k) const { for (const auto &r : all) if (r == k) return r; return ""; }
  std::string_view c(std::string_view k) const { for (const auto &r : all) if (r == k) return r; return std::string_view(); }
  std::string_view d(std::string_view k) const { for (const auto &r : all) if (r == k) return r; return all[0]; }
  std::string_view e(std::string_view k) const { for (const auto &r : all) if (r == k) return r; throw 1; }
  std::string_view h(std::string_view k) const { const auto &r = all[0]; if (r == k) return r; throw 1; }
  std::string_view i(std::string_view k) const { if (all[0] == k) return all[0]; return all[1]; }
};
int fa(const S1 &s) { auto v = s.a("k" + n(1)); return int(v.size()); }
int fb(const S1 &s) { auto v = s.b("k" + n(1)); return int(v.size()); }
int fc(const S1 &s) { auto v = s.c("k" + n(1)); return int(v.size()); }
int fd(const S1 &s) { auto v = s.d("k" + n(1)); return int(v.size()); }
int fe(const S1 &s) { auto v = s.e("k" + n(1)); return int(v.size()); }
int fh(const S1 &s) { auto v = s.h("k" + n(1)); return int(v.size()); }
int fi(const S1 &s) { auto v = s.i("k" + n(1)); return int(v.size()); }
}
