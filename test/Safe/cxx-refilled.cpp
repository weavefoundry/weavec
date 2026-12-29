// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 192: a string that was moved is there again when the
// library fills it, and an object when each member that owns is assigned.
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
void take(std::string s);
int a(std::istringstream &in) { for (std::string w; in >> w;) take(std::move(w)); return 0; }
int b(std::istringstream &in) { std::string w; while (in >> w) take(std::move(w)); return 0; }
int b2(std::istringstream &in) { std::string w; while (std::getline(in, w)) take(std::move(w)); return 0; }
int b3(std::istringstream &in) { std::string w, x; while (in >> w >> x) { take(std::move(w)); take(std::move(x)); } return 0; }
struct P { std::string name; int n; };
int r1(std::istringstream &in, std::vector<P> &out) { P p; while (in >> p.name >> p.n) out.push_back(std::move(p)); return 0; }
int r2(std::istringstream &in, std::vector<P> &out) { P p; while (std::getline(in, p.name)) { out.push_back(P{std::move(p.name), 1}); } return 0; }
int r3(std::istringstream &in) { std::string w; while (in >> w) take(std::move(w)); return int(w.size()); }
int r4() { std::string w; take(std::move(w)); std::istringstream in(w); std::string x; in >> x; return 0; } // expected-error {{'w' is used after it was moved [weavec-safe:owner-moved]}}
int r5(std::istringstream &in) { std::string w; take(std::move(w)); std::ws(in); return w.empty(); } // expected-error {{'w' is used after it was moved [weavec-safe:owner-moved]}}
int r6(std::istringstream &in) { std::string w = "abc"; std::string_view v = w; in >> w; return int(v.size()); } // expected-error {{'v' was taken from 'w' before the call to 'operator>>', which may change what 'w' owns [weavec-safe:stale-borrow]}}
struct Q { std::string name, note; std::vector<int> v; int n; };
void eat(Q q); void eats(std::vector<int> v);
void q1(Q q) { eat(std::move(q)); q.name = "a"; q.note = "b"; q.v = {1}; eat(std::move(q)); }
void q2(Q q) { eat(std::move(q)); q.name = "a"; q.note = "b"; eat(std::move(q)); } // expected-error {{'q' is used while its member 'v' is moved [weavec-safe:owner-moved]}}
void q3(Q q) { eat(std::move(q)); q.name = "a"; eats(q.v); } // expected-error {{'v' is used after it was moved [weavec-safe:owner-moved]}}
void q5(Q q, bool b) { eat(std::move(q)); if (b) { q.name = "a"; q.note = "b"; q.v.clear(); } eat(q); } // expected-error {{'q' is used after it was moved [weavec-safe:owner-moved]}}
struct Own { std::unique_ptr<int> p; std::string s; Own(Own &&o) : p(std::move(o.p)), s(std::move(o.s)) { } };
void eat(Own q);
void q6(Own q) { eat(std::move(q)); q.p = std::make_unique<int>(1); q.s = "x"; eat(std::move(q)); } // expected-error {{'q' is used after it was moved [weavec-safe:owner-moved]}}
struct D : Q { std::string more; };
void eat(D q);
void q7(D q) { eat(std::move(q)); q.more = "x"; eat(std::move(q)); } // expected-error {{'q' is used after it was moved [weavec-safe:owner-moved]}}
int r7(std::istringstream &in, std::vector<P> &out) { P p; while (in >> p.n >> p.name) out.push_back(std::move(p)); return 0; }
void q8(P p) { eat(Q{p.name}); take(std::move(p.name)); P o = std::move(p); (void)o; } // expected-error {{'p' is used while its member 'name' is moved [weavec-safe:owner-moved]}}
void q9(Q *q) { eat(std::move(*q)); q->name = "x"; eat(*q); }
struct N { P p; int k; }; void eat(N n);
void qa(N n) { eat(std::move(n)); n.p.name = "x"; eat(std::move(n)); } // expected-error {{'n' is used after it was moved [weavec-safe:owner-moved]}}
void qb(std::pair<std::string, int> n) { std::vector<std::pair<std::string, int>> v; v.push_back(std::move(n)); n.first = "x"; v.push_back(std::move(n)); }
