// RFC 0068, amendment 4: an object of a `WEAVEC_ALIASED` class that a
// `std::shared_ptr` leads to is a reference like one that a pointer leads to:
// a borrow into what it owns ends at a change of any that may be the same.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <memory>
#include <string>
#include <vector>
struct WEAVEC_ALIASED Node {
  std::vector<std::string> names;
  std::vector<std::shared_ptr<Node>> kids;
  std::shared_ptr<Node> next;
  std::weak_ptr<Node> up;
};
using Shared = std::shared_ptr<Node>;
std::size_t b1(Shared a, Shared b) {
  const std::string &s = a->names[0];
  b->names.clear();
  return s.size(); // expected-error {{'s' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
std::size_t b2(Shared a) {
  Shared b = a;
  const std::string &s = a->names[0];
  b->names.clear();
  return s.size(); // expected-error {{'s' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
std::size_t b3(std::vector<Shared> &v) {
  const std::string &s = v[0]->names[0];
  v[1]->names.clear();
  return s.size(); // expected-error {{'s' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t b4(Shared a, Node &b) {
  const std::string &s = a->kids[0]->names[0];
  b.kids.clear();
  return s.size(); // expected-error {{'s' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
std::size_t b5(Shared a, Shared b) {
  const std::string &s = a->kids[0]->names[0];
  b->kids.clear();
  return s.size(); // expected-error {{'s' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
std::size_t b6(Shared a) {
  const std::string &s = a->names[0];
  if (auto b = a->up.lock())
    b->names.clear();
  return s.size(); // expected-error {{'s' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
std::size_t b7(Shared a, Shared b) {
  for (auto &s : a->names) // expected-error {{the loop over 'a->names' continues after 'push_back', which may change it through another pointer [weavec-safe:stale-borrow]}}
    b->names.push_back(s);
  return 0;
}
std::size_t b8(Shared a) {
  Node *p = a.get();
  Shared c = a;
  for (auto &s : p->names) // expected-error {{the loop over 'p->names' continues after 'push_back', which may change it through another pointer [weavec-safe:stale-borrow]}}
    c->names.push_back(s);
  return 0;
}
void ok1(Shared a) {
  for (Shared n = a; n; n = n->next)
    n->names.push_back("x");
}
void ok2(Shared a) {
  for (Node *n = a.get(); n; n = n->next.get())
    n->names.push_back("x");
}
void ok3(Shared a) {
  for (auto &k : a->kids)
    k->names.push_back("x");
}
void ok4(Shared a, std::vector<Shared> &all) {
  for (auto &k : a->kids)
    all.push_back(k);
}
void ok5(const Shared &a) {
  for (auto &k : a->kids)
    ok5(k);
  a->names.clear();
}
std::size_t ok6() {
  auto a = std::make_shared<Node>();
  auto b = std::make_shared<Node>();
  a->names.push_back("x");
  for (auto &s : a->names)
    b->names.push_back(s);
  return b->names.size();
}
void ok7(Shared a) {
  auto &names = a->names;
  names.push_back("x");
  names.push_back("y");
}
void ok8(Shared a, Shared b) {
  b->names.push_back(a->names[0]);
}
void ok9(Shared a, Shared b) {
  auto t = a->names;
  b->names.insert(b->names.end(), t.begin(), t.end());
}
void ok10(Shared a, Shared b) {
  a->kids.push_back(b);
  b->up = a;
}
