// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// Classes that all point to each other, as those of a compiler's graphs do. Each
// is looked into once: a search that followed every path took minutes.
// expected-no-diagnostics
#include <map>
#include <string>
#include <vector>
#include <weavec.h>

struct T0;
struct T1;
struct T2;
struct T3;
struct T4;
struct T5;
struct T6;
struct T7;
struct T8;
struct T9;
struct T10;
struct T11;
struct T12;
struct T13;
struct T14;
struct T15;
struct WEAVEC_ALIASED T0 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T1 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T2 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T3 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T4 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T5 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T6 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T7 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T8 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T9 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T10 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T11 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T12 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T13 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T14 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};
struct WEAVEC_ALIASED T15 {
  std::vector<T0 *> p0;
  std::vector<T1 *> p1;
  std::vector<T2 *> p2;
  std::vector<T3 *> p3;
  std::vector<T4 *> p4;
  std::vector<T5 *> p5;
  std::vector<T6 *> p6;
  std::vector<T7 *> p7;
  std::vector<T8 *> p8;
  std::vector<T9 *> p9;
  std::vector<T10 *> p10;
  std::vector<T11 *> p11;
  std::vector<T12 *> p12;
  std::vector<T13 *> p13;
  std::vector<T14 *> p14;
  std::vector<T15 *> p15;
};

struct Line { std::string_view text; int number = 0; };
class Reader {
public:
  explicit Reader(T0 &root) : root_(root) {}
  void run(const std::vector<Line> &lines) {
    for (const Line &line : lines) {
      if (line.text.empty()) enter(line);
      else body(line);
    }
  }
private:
  void enter(const Line &line) { at_ = root_.p1.at(0); values_[std::string(line.text)] = at_; }
  void body(const Line &line);
  T0 &root_;
  T1 *at_ = nullptr;
  std::map<std::string, T1 *, std::less<>> values_;
};
