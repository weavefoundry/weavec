// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// An object of an aliased class that keeps its own place in the list that owns
// it (RFC 0068, amendment 6), and a class that keeps the places of its list's
// elements by the elements' addresses (RFC 0053, amendment 149).
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <weavec.h>

namespace graph {
class Function;
class Block;
class WEAVEC_ALIASED Inst {
  Block *parent_ = nullptr;
  std::list<std::unique_ptr<Inst>>::iterator self_;
};
class WEAVEC_ALIASED Block {
public:
  explicit Block(Function &parent) : parent_(&parent) {}
private:
  Function *parent_;
  std::list<std::unique_ptr<Inst>> insts_;
};
class WEAVEC_ALIASED Function {
public:
  Block &add() {
    blocks_.push_back(std::make_unique<Block>(*this));
    return *blocks_.back();
  }
  void eraseAll(const std::vector<Block *> &dead);
  void erase(Block &block) { eraseAll({&block}); }
private:
  std::vector<std::unique_ptr<Block>> blocks_;
};
} // namespace graph

namespace list {
class WEAVEC_ALIASED Block;
class WEAVEC_ALIASED Inst {
public:
  int id = 0;
  std::string name;
  using Place = std::list<std::unique_ptr<Inst>>::iterator;
  Block *parent_ = nullptr;
  Place self_;
};
class WEAVEC_ALIASED Block {
public:
  std::list<std::unique_ptr<Inst>> insts_;
  void add() {
    auto it = insts_.insert(insts_.end(), std::make_unique<Inst>());
    (*it)->self_ = it;
    (*it)->parent_ = this;
  }
  void remove(Inst &inst) { insts_.erase(inst.self_); }
};
struct Cursor { std::list<std::unique_ptr<Inst>>::iterator at; };
int b1(Block &b) {
  auto it = b.insts_.begin();
  b.insts_.clear();
  return (*it)->id; // expected-error {{'it' points into 'b.insts_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int b2(Block &b) {
  Cursor c{b.insts_.begin()};
  b.insts_.clear();
  return (*c.at)->id; // expected-error {{'c' points into 'b.insts_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int b3(Block &b) {
  Inst c;
  c.self_ = b.insts_.begin();
  b.insts_.clear();
  return (*c.self_)->id; // expected-error {{'c' points into 'b.insts_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int b4(Block &b) {
  std::string &s = b.insts_.front()->name;
  b.insts_.clear();
  return s.size(); // expected-error {{'s' points into 'b.insts_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int g2(Block &b) {
  Inst &i = *b.insts_.front();
  b.add();
  b.remove(i);
  return i.id;
}
int g3(Block &b) {
  Inst &i = *b.insts_.front();
  Inst *j = b.insts_.front().get();
  b.add();
  j->id = 1;
  b.remove(i);
  return i.id + j->id;
}
struct Holder { Inst inst; };
int b5(Block &b) {
  Holder c;
  c.inst.self_ = b.insts_.begin();
  b.insts_.clear();
  return (*c.inst.self_)->id; // expected-error {{'c' points into 'b.insts_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void b6(Block &b) {
  auto &p = b.insts_.front();
  b.insts_.clear();
  p->id = 3; // expected-error {{'p' points into 'b.insts_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::unique_ptr<Inst> g4(Block &b) {
  auto n = std::make_unique<Inst>();
  n->self_ = b.insts_.begin();
  return n;
}
} // namespace list

namespace map {
struct Inst { int opcode = 0; };
class Block {
public:
  void a(std::unique_ptr<Inst> inst, int k) {
    by_[k] = insts_.insert(insts_.end(), std::move(inst));
  }
  void b(std::unique_ptr<Inst> inst) {
    Inst *p = inst.get();
    where_[p] = insts_.insert(insts_.end(), std::move(inst));
  }
  void c(std::unique_ptr<Inst> inst) {
    Inst &added = *inst;
    auto it = insts_.insert(insts_.end(), std::move(inst));
    where_.emplace(&added, it);
  }
  void d(std::unique_ptr<Inst> inst) {
    auto it = insts_.insert(insts_.end(), std::move(inst));
    where_[it->get()] = it;
  }
  void e() {
    vals_.emplace_back();
    where_[&vals_.back()] = insts_.begin(); // expected-error {{'this->where_' would point into 'vals_', a part of the same object [weavec-safe:escape]}}
  }
private:
  std::list<std::unique_ptr<Inst>> insts_;
  std::vector<Inst> vals_;
  std::unordered_map<const Inst *, std::list<std::unique_ptr<Inst>>::iterator> where_;
  std::unordered_map<int, std::list<std::unique_ptr<Inst>>::iterator> by_;
};
} // namespace map
