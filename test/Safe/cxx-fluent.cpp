// RFC 0053 amendment 90: a chain of calls that each return the object
// (graph.add("a", f).add("b", g)) keeps in the one local, when no pointer leads
// from it to another such object.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

using Work = std::function<void()>;
struct G {
  G &add(const std::string &n, Work w, std::vector<std::string> after = {});
  void run();
  std::map<std::string, Work> m;
};
void ok1() {
  int n = 0;
  G g;
  g.add("a", [&] { ++n; }).add("b", [&] { ++n; });
  g.run();
}
void ok2() {
  int n = 0;
  G g;
  g.add("a", [&] { ++n; }).add("b", [&] { ++n; }).add("c", [&] { ++n; });
  g.run();
}
void no3(G &g) {
  int n = 0;
  g.add("a", [n] {}).add("b", [&] { ++n; }); // expected-error {{the lambda is kept by what 'add' keeps and captures 'n' by reference [weavec-safe:escape]}}
}
G &make();
void no4() {
  int n = 0;
  make().add("b", [&] { ++n; }); // expected-error {{the lambda is kept by what 'add' keeps and captures 'n' by reference [weavec-safe:escape]}}
}
struct T {
  T &child(const std::string &n);
  T &add(Work w);
  std::map<std::string, std::unique_ptr<T>> kids;
  Work w;
};
void ok5() {
  int n = 0;
  T t;
  t.child("a").add([&] { ++n; });
}
void no6() {
  G g;
  {
    int n = 0;
    g.add("a", [n] {}).add("b", [&] { ++n; });
  }
  g.run(); // expected-error {{'g' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
struct Sh {
  std::shared_ptr<Sh> up;
  Sh &add(Work w);
  Sh &parent();
  std::vector<Work> all;
};
void no10(std::shared_ptr<Sh> p) {
  int n = 0;
  Sh s;
  s.parent().add([&] { ++n; }); // expected-error {{the lambda is kept by what 'add' keeps and captures 'n' by reference [weavec-safe:escape]}}
}
struct Raw {
  Raw *up;
  Raw &add(Work w);
  Raw &parent();
  std::vector<Work> all;
};
void no11(Raw &p) {
  int n = 0;
  Raw s{&p};
  s.parent().add([&] { ++n; }); // expected-error {{the lambda is kept by what 'add' keeps and captures 'n' by reference [weavec-safe:escape]}}
}
struct Er {
  Er &add(Work w);
  std::vector<Work> all;
  std::function<Er &()> up;
  Er &parent();
};
void no12(Er &p) {
  int n = 0;
  Er s;
  s.parent().add([&] { ++n; }); // expected-error {{the lambda is kept by what 'add' keeps and captures 'n' by reference [weavec-safe:escape]}}
}
struct Rs;
struct R {
  Rs *rs;
  R &add(Work w);
};
struct Rs {
  std::vector<Work> all;
  R r();
  R &rr();
  std::vector<R> rv;
};
void no13(Rs &p) {
  int n = 0;
  p.rr().add([&] { ++n; }); // expected-error {{the lambda is kept by what 'add' keeps and captures 'n' by reference [weavec-safe:escape]}}
}
void ok14() {
  G g;
  {
    int n = 0;
    g.add("a", [n] {}).add("b", [&] { ++n; });
  }
}
struct G1 {
  G1 &add(Work w);
  std::map<std::string, Work> m;
};
struct G2 {
  G2 &add(Work w);
  std::map<std::string, Work> m;
  G2();
};
struct G3 {
  G3 &add(Work w);
  std::map<std::string, int> i;
  std::vector<Work> w;
};
struct G4 {
  G4 &add(Work w);
  std::vector<Work> w;
};
struct G5 {
  G5 &add(const std::string &n, Work w);
  std::vector<Work> w;
};
struct G6 {
  G6 &add(Work w, std::vector<std::string> a = {});
  std::vector<Work> w;
};
void ok21() {
  int n = 0;
  G1 g;
  g.add([&] { ++n; }).add([&] { ++n; });
}
void ok22() {
  int n = 0;
  G2 g;
  g.add([&] { ++n; }).add([&] { ++n; });
}
void ok23() {
  int n = 0;
  G3 g;
  g.add([&] { ++n; }).add([&] { ++n; });
}
void ok24() {
  int n = 0;
  G4 g;
  g.add([&] { ++n; }).add([&] { ++n; });
}
void ok25() {
  int n = 0;
  G5 g;
  g.add("a", [&] { ++n; }).add("b", [&] { ++n; });
}
void ok26() {
  int n = 0;
  G6 g;
  g.add([&] { ++n; }).add([&] { ++n; });
}
struct Job {
  std::string n;
  Work w;
};
struct G7 {
  G7 &add(Job j);
  std::vector<std::pair<std::string, Job>> w;
  std::tuple<int, Job> t;
};
void ok27() {
  int n = 0;
  G7 g;
  g.add({"a", [&] { ++n; }}).add({"a", [&] { ++n; }});
}
struct Si {
  std::weak_ptr<Si> up;
  Si &add(Work w);
  Si &parent();
  std::vector<Work> all;
};
void no30() {
  int n = 0;
  Si s;
  s.parent().add([&] { ++n; }); // expected-error {{the lambda is kept by what 'add' keeps and captures 'n' by reference [weavec-safe:escape]}}
}
