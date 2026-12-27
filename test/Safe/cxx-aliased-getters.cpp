// RFC 0053 amendment 130: a member function whose body keeps nothing of its
// object, which is of an aliased class, keeps nothing for its callers.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>
class WEAVEC_ALIASED Node;
struct WEAVEC_ALIASED List {
  std::vector<const Node *> all;
  void add(const Node &WEAVEC_ESCAPES n) { all.push_back(&n); }
};
class WEAVEC_ALIASED Node {
public:
  int id() const { return id_; }
  void put(List &list) const { list.all.push_back(this); } // 1
  const Node &self() const { return *this; }
  virtual int v() const { return id_; }
  virtual ~Node() = default;
  void add(List &list) const { list.add(*this); } // 4
  void lam(std::vector<std::function<int()>> &f) const {
    f.push_back([this] { return id_; }); // expected-error {{the lambda is kept by 'f' and captures 'this' [weavec-safe:escape]}}
  } // 5
  const Node *me() const { return this; }

private:
  int id_ = 0;
};
void b1(List &l, const Node &WEAVEC_BORROWED n) {
  n.put(l); // expected-error {{the address of 'n' is kept by 'put', and 'b1' only borrows it [weavec-safe:escape]}}
}
void b2(List &l, const Node &WEAVEC_BORROWED n) {
  l.all.push_back(&n.self()); // expected-error {{the address of 'n' is kept by 'push_back', and 'b2' only borrows it [weavec-safe:escape]}}
}
void b2b(List &l, const Node &WEAVEC_BORROWED n) {
  l.all.push_back(n.me()); // expected-error {{the address of 'n' is kept by 'push_back', and 'b2b' only borrows it [weavec-safe:escape]}}
}
void b4(List &l, const Node &WEAVEC_BORROWED n) {
  n.add(l); // expected-error {{the address of 'n' is kept by 'add', and 'b4' only borrows it [weavec-safe:escape]}}
}
void b5(std::vector<std::function<int()>> &f, const Node &WEAVEC_BORROWED n) {
  n.lam(f);
}
void c1(List &l) {
  Node n;
  n.put(l); // expected-error {{a borrow of 'n' is stored in 'l', which outlives it [weavec-safe:escape]}}
}
void c2(List &l) {
  Node n;
  l.all.push_back(&n.self()); // expected-error {{a borrow of 'n' is stored in 'l.all', which outlives it [weavec-safe:escape]}}
}
void c3(List &l) {
  Node n;
  const Node &m = n.self();
  l.add(m);
}
int ok(const Node &WEAVEC_BORROWED n) {
  return n.id() + n.self().id();
}
int okv(const Node &WEAVEC_BORROWED n) {
  return n.v(); // expected-error {{the address of 'n' is kept by 'v', and 'okv' only borrows it [weavec-safe:escape]}}
}
namespace editor {
struct WEAVEC_ALIASED Node {
  int id = 0;
  Node *parent = nullptr;
};
class WEAVEC_ALIASED Document {
public:
  const Node &root() const { return *root_; }

private:
  std::unique_ptr<Node> root_ = std::make_unique<Node>();
};
class Editor {
public:
  const Document &document() const { return document_; }

private:
  Document document_;
};
int rootOf(const Editor &editor) {
  return editor.document().root().id;
}
} // namespace editor
