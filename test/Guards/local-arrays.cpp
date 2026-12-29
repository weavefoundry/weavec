// RFC 0056 amendment 76: a local that has an array in it is recorded where a
// pointer to the array, or a reference to the local, goes where the function
// does not follow it: a member, a constructor, an element, a capture, what a
// function of the library keeps or gives back. Where the array ends is then
// known wherever it is indexed: what follows it are the local's other members,
// and no redzone.
// RUN: %weavec_cxx -std=c++20 -O2 -w -fweavec-safe %s -o %t.0
// RUN: %t.0 2>&1 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -w -fweavec-safe %s -o %t.1
// RUN: %t.1 2>&1 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -w -fweavec-safe -fweavec-safe-checks=full %s -o %t.2
// RUN: %t.2 2>&1 | FileCheck %s
// CHECK-COUNT-37: weavec: {{pointer-out-of-bounds|bounds-conversion}} at
// CHECK: {{^}}inside: 37 of 37 ran, past it: 0 of 37
#include <unistd.h>
#include <weavec.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <sys/wait.h>
struct Row {
  int cells[4];
  int sum;
};
struct Grid {
  int before;
  int cells[4][4];
  Row rows[3];
  double after[8];
  std::array<int, 4> arr;
  std::array<Row, 2> pair;
  char name[8];
  char rest[24];
};
struct View {
  const int *p;
  int n;
  __attribute__((noinline)) int at(int i) const { return p[i]; }
};
struct Text {
  const char *p;
  __attribute__((noinline)) int at(int i) const { return p[i]; }
};
struct Ref {
  const Row &r;
  __attribute__((noinline)) int at(int i) const {
    const int *p = r.cells;
    return p[i];
  }
};
struct Mut {
  int *p;
  explicit Mut(Row &r WEAVEC_LIFETIMEBOUND) : p(r.cells) {}
  __attribute__((noinline)) void set(int i, int v) { p[i] = v; }
};
struct Node {
  Row row;
  Node *next;
};
__attribute__((noinline)) static int first(const std::vector<View> &v, int i) {
  return v.front().p[i];
}
template <class T>
struct Slice {
  T *b;
  T *e;
  __attribute__((noinline)) T &operator[](int i) const { return b[i]; }
};
__attribute__((noinline)) static int go0(int i) {
  Grid g{};
  Grid h{};
  View v{g.rows[1].cells, 4};
  return v.at(i);
}
__attribute__((noinline)) static int go1(int i) {
  Grid g{};
  Grid h{};
  Text v{g.name};
  return v.at(i * 2);
}
__attribute__((noinline)) static int go2(int i) {
  Grid g{};
  Grid h{};
  Ref v{g.rows[1]};
  return v.at(i);
}
__attribute__((noinline)) static int go3(int i) {
  Grid g{};
  Grid h{};
  Mut m(g.rows[0]);
  m.set(i, 3);
  return g.rows[0].cells[0];
}
__attribute__((noinline)) static int go4(int i) {
  Grid g{};
  Grid h{};
  Slice<int> s{g.rows[2].cells, g.rows[2].cells + 4};
  return s[i];
}
__attribute__((noinline)) static int go5(int i) {
  Grid g{};
  Grid h{};
  Slice<int> s;
  s.b = g.rows[2].cells;
  s.e = s.b + 4;
  return s[i];
}
__attribute__((noinline)) static int go6(int i) {
  Grid g{};
  Grid h{};
  auto f = [p = g.rows[0].cells](int k) { return p[k]; };
  std::function<int(int)> k = f;
  return k(i);
}
__attribute__((noinline)) static int go7(int i) {
  Grid g{};
  Grid h{};
  Node n{};
  Node m{};
  n.next = &m;
  View v{n.next->row.cells, 4};
  return v.at(i);
}
__attribute__((noinline)) static int go8(int i) {
  Grid g{};
  Grid h{};
  Row r[3] = {};
  View v{r[1].cells, 4};
  return v.at(i);
}
__attribute__((noinline)) static int go9(int i) {
  Grid g{};
  Grid h{};
  auto t = std::make_tuple(&g.rows[0].cells[0], 4);
  return std::get<0>(t)[i];
}
__attribute__((noinline)) static int go10(int i) {
  Grid g{};
  Grid h{};
  std::array<Row, 3> r{};
  View v{r[1].cells, 4};
  return v.at(i);
}
__attribute__((noinline)) static int go11(int i) {
  Grid g{};
  Grid h{};
  View v{g.arr.data(), 4};
  return v.at(i);
}
__attribute__((noinline)) static int go12(int i) {
  Grid g{};
  Grid h{};
  View v{&g.arr[0], 4};
  return v.at(i);
}
__attribute__((noinline)) static int go13(int i) {
  Grid g{};
  Grid h{};
  Slice<int> v{std::begin(g.rows[1].cells), std::end(g.rows[1].cells)};
  return v[i];
}
__attribute__((noinline)) static int go14(int i) {
  Grid g{};
  Grid h{};
  int *p = std::find(g.rows[1].cells, g.rows[1].cells + 4, 0);
  View v{p, 4};
  return v.at(i);
}
__attribute__((noinline)) static int go15(int i) {
  Grid g{};
  Grid h{};
  Row *p = std::find_if(std::begin(g.rows), std::end(g.rows),
                        [](const Row &r) { return r.sum == 0; });
  if (p == std::end(g.rows))
    return 0;
  View v{p->cells, 4};
  return v.at(i);
}
__attribute__((noinline)) static int go16(int i) {
  Grid g{};
  Grid h{};
  std::span<int> s(g.rows[1].cells);
  View v{s.data(), 4};
  return v.at(i);
}
__attribute__((noinline)) static int go17(int i) {
  Grid g{};
  Grid h{};
  std::vector<const int *> v;
  v.push_back(g.rows[1].cells);
  return v[0][i];
}
__attribute__((noinline)) static int go18(int i) {
  Grid g{};
  Grid h{};
  std::vector<const int *> v{g.rows[0].cells, g.rows[1].cells};
  return v[1][i];
}
__attribute__((noinline)) static int go19(int i) {
  Grid g{};
  Grid h{};
  std::optional<View> v = View{g.rows[1].cells, 4};
  return v->at(i);
}
__attribute__((noinline)) static int go20(int i) {
  Grid g{};
  Grid h{};
  std::array<const char *, 2> n{g.name, h.name};
  return n[1][i * 2];
}
__attribute__((noinline)) static int go21(int i) {
  Grid g{};
  Grid h{};
  std::pair<const char *, int> n{g.name, 8};
  return n.first[i * 2];
}
__attribute__((noinline)) static int go22(int i) {
  Grid g{};
  Grid h{};
  std::vector<const char *> n;
  n.push_back(g.name);
  return n[0][i * 2];
}
__attribute__((noinline)) static int go23(int i) {
  Grid g{};
  Grid h{};
  View v{g.pair[1].cells, 4};
  return v.at(i);
}
__attribute__((noinline)) static int go24(int i) {
  Grid g{};
  Grid h{};
  View v{g.pair.back().cells, 4};
  return v.at(i);
}
__attribute__((noinline)) static int go25(int i) {
  Grid g{};
  Grid h{};
  std::string_view s(g.name, 8);
  Text v{s.data()};
  return v.at(i * 2);
}
__attribute__((noinline)) static int go26(int i) {
  Grid g{};
  Grid h{};
  const Row &r = g.rows[1];
  View v{r.cells, 4};
  return v.at(i);
}
__attribute__((noinline)) static int go27(int i) {
  Grid g{};
  Grid h{};
  for (Row &r : g.rows) {
    View v{r.cells, 4};
    if (&r != g.rows)
      return v.at(i);
  }
  return 0;
}
__attribute__((noinline)) static int go28(int i) {
  Grid g{};
  Grid h{};
  auto f = [&g](int k) {
    View v{g.rows[1].cells, 4};
    return v.at(k);
  };
  return f(i);
}
__attribute__((noinline)) static int go29(int i) {
  Grid g{};
  Grid h{};
  auto f = [&](int k) {
    const Row &r = g.rows[1];
    return Ref{r}.at(k);
  };
  return f(i);
}
__attribute__((noinline)) static int go30(int i) {
  Grid g{};
  Grid h{};
  Grid *p = &g;
  View v{p->rows[1].cells, 4};
  return v.at(i);
}
__attribute__((noinline)) static int go31(int i) {
  Grid g{};
  Grid h{};
  auto it = g.arr.begin();
  const int *p = &*it;
  View v{p, 4};
  return v.at(i);
}
__attribute__((noinline)) static int go32(int i) {
  Grid g{};
  Grid h{};
  int *p = std::min_element(g.rows[1].cells, g.rows[1].cells + 4);
  return Slice<int>{p, p}[i];
}
__attribute__((noinline)) static int go33(int i) {
  Grid g{};
  Grid h{};
  auto [x, c, r, arr, pr, d, n, e] = g;
  View v{r[0].cells, 4};
  return v.at(i);
}
__attribute__((noinline)) static int go34(int i) {
  Grid g{};
  Grid h{};
  View v{std::as_const(g).rows[1].cells, 4};
  return v.at(i);
}
__attribute__((noinline)) static int go35(int i) {
  Grid g{};
  Grid h{};
  View v{std::data(g.rows[1].cells), 4};
  return v.at(i);
}
__attribute__((noinline)) static int go36(int i) {
  Grid g{};
  Grid h{};
  Grid k = g;
  View v{k.rows[1].cells, 4};
  return v.at(i);
}
static int go(int which, int i) {
  switch (which) {
  case 0:
    return go0(i);
  case 1:
    return go1(i);
  case 2:
    return go2(i);
  case 3:
    return go3(i);
  case 4:
    return go4(i);
  case 5:
    return go5(i);
  case 6:
    return go6(i);
  case 7:
    return go7(i);
  case 8:
    return go8(i);
  case 9:
    return go9(i);
  case 10:
    return go10(i);
  case 11:
    return go11(i);
  case 12:
    return go12(i);
  case 13:
    return go13(i);
  case 14:
    return go14(i);
  case 15:
    return go15(i);
  case 16:
    return go16(i);
  case 17:
    return go17(i);
  case 18:
    return go18(i);
  case 19:
    return go19(i);
  case 20:
    return go20(i);
  case 21:
    return go21(i);
  case 22:
    return go22(i);
  case 23:
    return go23(i);
  case 24:
    return go24(i);
  case 25:
    return go25(i);
  case 26:
    return go26(i);
  case 27:
    return go27(i);
  case 28:
    return go28(i);
  case 29:
    return go29(i);
  case 30:
    return go30(i);
  case 31:
    return go31(i);
  case 32:
    return go32(i);
  case 33:
    return go33(i);
  case 34:
    return go34(i);
  case 35:
    return go35(i);
  case 36:
    return go36(i);
  }
  return 0;
}
WEAVEC_UNSAFE static bool runs(int which, int i) {
  const pid_t child = fork();
  if (child == 0)
    _exit(go(which, i));
  int status = 0;
  return waitpid(child, &status, 0) == child && WIFEXITED(status) &&
         WEXITSTATUS(status) == 0;
}
int main() {
  constexpr int Cases = 37;
  int inside = 0;
  int past = 0;
  for (int i = 0; i < Cases; i++) {
    inside += runs(i, 3);
    past += runs(i, 4);
  }
  std::printf("inside: %d of %d ran, past it: %d of %d\n", inside, Cases, past,
              Cases);
}
