// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 169: `v[i] = std::move(v[last])`: an assignment that only copies
// or moves the members may be given the element itself.
#include <memory>
#include <string>
#include <utility>
#include <vector>
struct Name { std::string text; int n; };
struct Own { std::string text; Own() = default; Own(Own &&) = default; Own &operator=(Own &&o) { text.clear(); text = o.text; return *this; } };
struct Has { Own own; };
struct Node { std::unique_ptr<Node> next; std::string s; };
void ok1(std::vector<Name> &v, std::size_t i, std::size_t j) { v[i] = std::move(v[j]); }
void ok2(std::vector<Name> &v) { v[0] = std::move(v.back()); v.pop_back(); }
void ok3(std::vector<std::unique_ptr<Name>> &v) { *v[0] = std::move(*v.back()); v.pop_back(); }
void bad1(std::vector<Own> &v, std::size_t i, std::size_t j) { v[i] = std::move(v[j]); } // expected-error {{'v[i]', which 'operator=' may change, may be 'std::move(v[j])' [weavec-safe:call-alias]}}
void bad2(std::vector<Has> &v, std::size_t i, std::size_t j) { v[i] = std::move(v[j]); } // expected-error {{'v[i]', which 'operator=' may change, may be 'std::move(v[j])' [weavec-safe:call-alias]}}
void bad3(Node &n) { n = std::move(*n.next); } // expected-error {{'std::move(*n.next)' points into 'n', which 'operator=' may change [weavec-safe:call-alias]}}
void bad4(std::vector<Node> &n) { n[0] = std::move(*n[0].next); } // expected-error {{'std::move(*n[0].next)' points into 'n', which 'operator=' may change through 'n[0]' [weavec-safe:call-alias]}}
void bad5(std::vector<Node> &n, int i, int j) { n[i] = std::move(*n[j].next); } // expected-error {{'std::move(*n[j].next)' points into 'n', which 'operator=' may change through 'n[i]' [weavec-safe:call-alias]}}
void bad6(Node &n) { n = Node{std::move(n.next), std::move(n.s)}; }
struct CNode { std::vector<CNode> kids; std::string s; };
void bad7(CNode &n) { n = n.kids[0]; } // expected-error {{'n.kids[0]' points into 'n', which 'operator=' may change [weavec-safe:call-alias]}}
void bad8(CNode &n) { n = std::move(n.kids[0]); } // expected-error {{'std::move(n.kids[0])' points into 'n', which 'operator=' may change [weavec-safe:call-alias]}}
void bad9(std::vector<CNode> &n, int i, int j) { n[i] = std::move(n[j].kids[0]); } // expected-error {{'std::move(n[j].kids[0])' points into 'n', which 'operator=' may change through 'n[i]' [weavec-safe:call-alias]}}
void bad10(std::vector<CNode> &n, int i, int j) { n[i] = n[j].kids[0]; } // expected-error {{'n[j].kids[0]' points into 'n', which 'operator=' may change through 'n[i]' [weavec-safe:call-alias]}}
void ok4(std::vector<CNode> &n, int i, int j) { n[i] = std::move(n[j]); }
int bad11(std::vector<Name> &v) { const char &c = v[0].text[0]; v[0] = std::move(v[1]); return c; } // expected-error {{'c' points into 'v', and 'v[1]' was moved [weavec-safe:stale-borrow]}}
void ok5(CNode &n, int i) { n.kids[i] = std::move(n.kids.back()); n.kids.pop_back(); }
void bad12(CNode &n, int i) { n.kids[i] = std::move(n.kids[0].kids.back()); } // expected-error {{'std::move(n.kids[0].kids.back())' points into 'n.kids', which 'operator=' may change through 'n.kids[i]' [weavec-safe:call-alias]}}
void bad13(std::vector<CNode> &v, int i) { v[i] = std::move(v.back().kids[0]); } // expected-error {{'std::move(v.back().kids[0])' points into 'v', which 'operator=' may change through 'v[i]' [weavec-safe:call-alias]}}
struct PO { std::vector<PO> kids; std::unique_ptr<Own> own; };
void bad14(std::vector<PO> &v, int i, int j) { v[i] = std::move(v[j]); } // expected-error {{'v[i]', which 'operator=' may change, may be 'std::move(v[j])' [weavec-safe:call-alias]}}
void ok7(std::vector<Name> &v, int i, int j) { Name &a = v[i]; Name &b = v[j]; a = b; }
void bad15(std::vector<CNode> &v, int i, int j) { CNode &a = v[i]; CNode &b = v[j].kids[0]; a = b; } // expected-error {{'b' points into 'v', which 'operator=' may change through 'a' [weavec-safe:call-alias]}}
