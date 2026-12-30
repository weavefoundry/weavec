// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 248: what a member holds of others by plain pointers
// alone, in however many containers, is no view that a polymorphic object
// would hide (amendment 239).
// expected-no-diagnostics
#include <list>
#include <map>
#include <unordered_map>
#include <set>
#include <tuple>
#include <string_view>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
struct Tree { struct Node { int *n; std::vector<int *> f; int d; }; std::vector<int *> nodes; const int *root = nullptr; std::unordered_map<const int *, Node> m; }; struct Loop { int *h; std::set<const int *> b; Loop *up; }; struct Loops { std::vector<Loop> l; };
struct Ca { std::optional<Loops> x; }; struct Pa { virtual ~Pa() = default; virtual int run(Ca &c) = 0; }; class Ma { struct Step { std::unique_ptr<Pa> p; }; Ca cache_; public: int step(Step &s); };
int Ma::step(Step &s) { return s.p->run(cache_); }
struct Cb { std::vector<Loop> x; }; struct Pb { virtual ~Pb() = default; virtual int run(Cb &c) = 0; }; class Mb { struct Step { std::unique_ptr<Pb> p; }; Cb cache_; public: int step(Step &s); };
int Mb::step(Step &s) { return s.p->run(cache_); }
struct Cc { Loops x; }; struct Pc { virtual ~Pc() = default; virtual int run(Cc &c) = 0; }; class Mc { struct Step { std::unique_ptr<Pc> p; }; Cc cache_; public: int step(Step &s); };
int Mc::step(Step &s) { return s.p->run(cache_); }
struct Cd { std::tuple<std::optional<Tree>, std::optional<Loops>> x; }; struct Pd { virtual ~Pd() = default; virtual int run(Cd &c) = 0; }; class Md { struct Step { std::unique_ptr<Pd> p; }; Cd cache_; public: int step(Step &s); };
int Md::step(Step &s) { return s.p->run(cache_); }
struct Ce { std::tuple<std::optional<Loops>> x; }; struct Pe { virtual ~Pe() = default; virtual int run(Ce &c) = 0; }; class Me { struct Step { std::unique_ptr<Pe> p; }; Ce cache_; public: int step(Step &s); };
int Me::step(Step &s) { return s.p->run(cache_); }
struct Cf { std::set<const int*> x; }; struct Pf { virtual ~Pf() = default; virtual int run(Cf &c) = 0; }; class Mf { struct Step { std::unique_ptr<Pf> p; }; Cf cache_; public: int step(Step &s); };
int Mf::step(Step &s) { return s.p->run(cache_); }
struct Cg { std::unordered_map<const int *, Loops> x; }; struct Pg { virtual ~Pg() = default; virtual int run(Cg &c) = 0; }; class Mg { struct Step { std::unique_ptr<Pg> p; }; Cg cache_; public: int step(Step &s); };
int Mg::step(Step &s) { return s.p->run(cache_); }
struct Ch { std::unordered_map<const int *, std::optional<Loops>> x; }; struct Ph { virtual ~Ph() = default; virtual int run(Ch &c) = 0; }; class Mh { struct Step { std::unique_ptr<Ph> p; }; Ch cache_; public: int step(Step &s); };
int Mh::step(Step &s) { return s.p->run(cache_); }
struct Ci { std::unordered_map<const int *, Tree> x; }; struct Pi { virtual ~Pi() = default; virtual int run(Ci &c) = 0; }; class Mi { struct Step { std::unique_ptr<Pi> p; }; Ci cache_; public: int step(Step &s); };
int Mi::step(Step &s) { return s.p->run(cache_); }
struct Cj { std::unordered_map<const int *, std::tuple<Tree>> x; }; struct Pj { virtual ~Pj() = default; virtual int run(Cj &c) = 0; }; class Mj { struct Step { std::unique_ptr<Pj> p; }; Cj cache_; public: int step(Step &s); };
int Mj::step(Step &s) { return s.p->run(cache_); }
struct Ck { std::unordered_map<const int *, std::tuple<std::optional<Loops>>> x; }; struct Pk { virtual ~Pk() = default; virtual int run(Ck &c) = 0; }; class Mk { struct Step { std::unique_ptr<Pk> p; }; Ck cache_; public: int step(Step &s); };
int Mk::step(Step &s) { return s.p->run(cache_); }
struct Cl { std::unordered_map<const int *, std::tuple<int*, Loops>> x; }; struct Pl { virtual ~Pl() = default; virtual int run(Cl &c) = 0; }; class Ml { struct Step { std::unique_ptr<Pl> p; }; Cl cache_; public: int step(Step &s); };
int Ml::step(Step &s) { return s.p->run(cache_); }
