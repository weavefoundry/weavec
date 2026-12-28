// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0068, amendment 6: what a function of the program finds or fills and
// hands out: nodes of a pool, a cached analysis of a graph, an item of a
// worklist. A reference to an object of an aliased class is one, however deep
// in the types that hold it, and what gave it does not own it.
#include <array>
#include <list>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <weavec.h>

namespace two_nodes {
class WEAVEC_ALIASED Block {
public:
  void addTarget(Block &target);
private:
  std::vector<Block *> targets_;
  std::unique_ptr<Block> next_;
};
class Function {
public:
  Block &get(int id);
private:
  std::vector<std::unique_ptr<Block>> blocks_;
};
void connect(Function &function) {
  Block &a = function.get(1);
  Block &b = function.get(2);
  a.addTarget(b);
}
} // namespace two_nodes

namespace cache {
struct WEAVEC_ALIASED Node { int id = 0; };
struct Tree { std::vector<Node *> order; };
class Cache {
public:
  std::shared_ptr<const Tree> get(Node &root);
private:
  std::map<const Node *, std::shared_ptr<const Tree>> trees_;
};
std::size_t both(Cache &cache, Node &a, Node &b) {
  const std::shared_ptr<const Tree> first = cache.get(a);
  const std::shared_ptr<const Tree> second = cache.get(b);
  return first->order.size() + second->order.size();
}
} // namespace cache

namespace worklist {
class WEAVEC_ALIASED Node {
public:
  void replaceBy(Node &other);
private:
  Node *next_ = nullptr;
};
template <typename T> class Worklist {
public:
  void push(T *item) { stack_.push_back(item); }
  T *pop() {
    T *item = stack_.back();
    stack_.pop_back();
    return item;
  }
private:
  std::vector<T *> stack_;
};
void run(Node &root) {
  Worklist<Node> work;
  work.push(&root);
  Node *node = work.pop();
  node->replaceBy(root);
}
} // namespace worklist

namespace uses {
class Node;
struct Use { Node *user = nullptr; };
class WEAVEC_ALIASED Node {
public:
  const std::vector<Use> &uses() const { return uses_; }
private:
  std::vector<Use> uses_;
};
template <typename T> class Worklist {
public:
  void push(T *item) { stack_.push_back(item); }
  T *pop() {
    if (stack_.empty())
      return nullptr;
    T *item = stack_.back();
    stack_.pop_back();
    return item;
  }
private:
  std::vector<T *> stack_;
};
class Pass {
public:
  void run() {
    while (Node *node = work_.pop())
      for (const Use &use : node->uses())
        work_.push(use.user);
  }
private:
  Worklist<Node> work_;
};
} // namespace uses

namespace filled {
class Instr;
class WEAVEC_ALIASED Value {
  Instr *instr_ = nullptr;
};
class WEAVEC_ALIASED Instr : public Value {
};
template <typename T> struct Pool { std::vector<std::unique_ptr<T>> objects; };
struct WEAVEC_ALIASED Function {
  Pool<Instr> instrs;
};
struct WEAVEC_ALIASED Module { std::vector<std::unique_ptr<Function>> functions; };
struct File { std::string text; };
struct Diagnostics { const File &file; };
void compile(Diagnostics &diagnostics, Module &module);
std::unique_ptr<Module> load(const std::string &text) {
  const File file{text};
  Diagnostics diagnostics{file};
  auto module = std::make_unique<Module>();
  compile(diagnostics, *module);
  return module;
}
} // namespace filled

namespace polymorphic {
class Function;
class WEAVEC_ALIASED Value {
public:
  virtual ~Value() = default;
};
class WEAVEC_ALIASED Instruction final : public Value {
  std::vector<Value *> operands_;
};
class WEAVEC_ALIASED BasicBlock {
public:
  explicit BasicBlock(Function &parent) : parent_(&parent) {}
  ~BasicBlock();
  Function *parent_;
  std::unique_ptr<Instruction> first_;
};
class WEAVEC_ALIASED Function {
  BasicBlock &addBlock();
  std::list<std::unique_ptr<BasicBlock>> blocks_;
};
BasicBlock &Function::addBlock() {
  blocks_.push_back(std::make_unique<BasicBlock>(*this));
  return *blocks_.back();
}
} // namespace polymorphic

namespace range {
struct WEAVEC_ALIASED Inst {
  Inst *next() { return after.get(); }
  std::unique_ptr<Inst> after;
};
struct Range {
  struct Iterator {
    Inst *at = nullptr;
    Inst &operator*() const { return *at; }
    Iterator &operator++() { at = at->next(); return *this; }
    bool operator==(const Iterator &) const = default;
  };
  Inst *first = nullptr;
  Iterator begin() const { return {first}; }
  Iterator end() const { return {}; }
};
struct WEAVEC_ALIASED Block {
  Range instructions() { return {first.get()}; }
  std::unique_ptr<Inst> first;
};
class Names {
public:
  explicit Names(Block &block) {
    for (Inst &each : block.instructions())
      numbers_.emplace(&each, numbers_.size());
  }
private:
  std::unordered_map<const Inst *, std::size_t> numbers_;
};
} // namespace range

namespace destroyed {
class WEAVEC_ALIASED Block {
public:
  int id = 0;
private:
  std::vector<Block *> predecessors_;
};
class Builder {
public:
  explicit Builder(Block &entry) : entry_(entry) {}
  ~Builder();
  int read(int variable) { return read(variable, *block_); }
  int read(int variable, Block &block);
private:
  Block &entry_;
  Block *block_ = nullptr;
};
} // namespace destroyed

namespace query {
template <typename T> class Pool { std::vector<std::unique_ptr<T>> objects_; };
class Function;
class WEAVEC_ALIASED Block {
public:
  const std::vector<Block *> &predecessors() const { return predecessors_; }
private:
  Function *parent_ = nullptr;
  std::vector<Block *> predecessors_;
};
class WEAVEC_ALIASED Function { Pool<Block> blocks_; };
class Tree {
public:
  bool dominates(const Block &above, const Block &below) const;
  const std::vector<Block *> &order() const { return order_; }
private:
  std::vector<Block *> order_;
  std::unordered_map<const Block *, int> depths_;
};
int backEdges(const Tree &tree) {
  int count = 0;
  const std::vector<Block *> order = tree.order();
  for (Block *header : order)
    for (Block *from : header->predecessors())
      if (tree.dominates(*header, *from))
        ++count;
  return count;
}
} // namespace query

namespace links {
struct WEAVEC_ALIASED Loop { int depth = 0; std::string name; };
struct Plain { int depth = 0; };
struct Info {
  std::vector<std::unique_ptr<Loop>> loops;
  std::unordered_map<int, Loop *> by;
};
struct Flat {
  std::vector<Loop> loops;
  std::unordered_map<int, Loop *> by;
};
struct Viewed {
  std::vector<std::unique_ptr<Loop>> loops;
  std::unordered_map<int, Loop *> by;
  std::string_view name;
};
struct One {
  Loop loop;
  Loop *it = nullptr;
};
struct Arr {
  std::array<std::unique_ptr<Loop>, 2> loops;
  Loop *it = nullptr;
};
Info g1() {
  Info info;
  info.loops.push_back(std::make_unique<Loop>());
  info.by[1] = info.loops[0].get();
  return info;
}
Viewed b2() {
  Viewed info;
  info.loops.push_back(std::make_unique<Loop>());
  info.name = info.loops[0]->name;
  return info; // expected-error {{what is returned points into 'info.loops', which does not outlive the function [weavec-safe:escape]}}
}
One b3() {
  One one;
  one.it = &one.loop;
  return one; // expected-error {{'one' holds a borrow of 'one.loop' and is returned [weavec-safe:escape]}}
}
Arr g2() {
  Arr a;
  a.loops[0] = std::make_unique<Loop>();
  a.it = a.loops[0].get();
  return a;
}
Info g3() {
  Info info;
  info.loops.push_back(std::make_unique<Loop>());
  info.by[1] = info.loops[0].get();
  Info other = std::move(info);
  return other;
}
} // namespace links

namespace bad {
class WEAVEC_ALIASED Node {
public:
  const std::vector<int> &uses() const { return uses_; }
  void add(int n) { uses_.push_back(n); }
  void link(Node &other);
  void take(Node &other);
  std::string name;
  std::vector<int> uses_;
  std::unique_ptr<Node> child_;
};
template <typename T> class Worklist {
public:
  void push(T *item) { stack_.push_back(item); }
  T *pop() {
    T *item = stack_.back();
    stack_.pop_back();
    return item;
  }
  const std::vector<T *> &all() const { return stack_; }
  T *const *first() const { return stack_.data(); }
  std::span<T *const> span() const { return stack_; }
  std::vector<T *> stack_;
};
struct Pool { // holds the nodes themselves
  Node *get(int i) { return nodes[i].get(); }
  Node *at(int i);
  std::vector<std::unique_ptr<Node>> nodes;
};
struct Flat {
  Node *at(int i);
  std::vector<Node> nodes;
};
void a3(Worklist<Node> &work, Node *m) {
  for (Node *n : work.all()) // expected-error {{the loop over 'work.all()' continues after 'push' may have changed 'work.stack_' [weavec-safe:stale-borrow]}}
    work.push(m), n->add(1);
}
void a4(Worklist<Node> &work, Node *m) {
  Node *const *n = work.first();
  work.push(m);
  (*n)->add(1); // expected-error {{'n' points into 'work.stack_', which 'push' may have changed [weavec-safe:stale-borrow]}}
}
void a5(Worklist<Node> &work, Node *m) {
  std::span<Node *const> n = work.span();
  work.push(m);
  n[0]->add(1); // expected-error {{'n' points into 'work.stack_', which 'push' may have changed [weavec-safe:stale-borrow]}}
}
int a6(Flat &flat) {
  Node *n = flat.at(0);
  flat.nodes.clear();
  return n->uses()[0]; // expected-error {{'n' points into 'flat.nodes', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int a7(Pool &pool) {
  Node *n = pool.at(0);
  pool.nodes.clear();
  return n->uses()[0]; // expected-error {{'n' points into 'pool.nodes', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void a9(Worklist<Node> &work, Node &other) {
  Node *n = work.pop();
  for (int u : n->uses()) // expected-error {{the loop over 'n->uses()' continues after 'add', which may change it through another pointer [weavec-safe:stale-borrow]}}
    other.add(u);
}
struct Tree { std::vector<Node *> order; std::string text; };
struct Named { std::vector<Node *> order; std::string_view text; };
struct Cache {
  std::shared_ptr<const Tree> get(Node &root);
  const Tree &ref(Node &root);
  Named named(Node &root);
  std::map<const Node *, std::shared_ptr<const Tree>> trees_;
  std::map<const Node *, std::string> texts_;
};
std::size_t b1(Cache &cache, Node &a, Node &b) {
  const Tree &first = cache.ref(a);
  cache.get(b);
  return first.order.size(); // expected-error {{'first' points into 'cache', which 'get' may have changed [weavec-safe:stale-borrow]}}
}
char b2(Cache &cache, Node &a, Node &b) {
  Named first = cache.named(a);
  cache.get(b);
  return first.text[0]; // expected-error {{'first' points into 'cache', which 'get' may have changed [weavec-safe:stale-borrow]}}
}
Tree b4() {
  Node node;
  Tree tree;
  tree.order.push_back(&node);
  return tree; // expected-error {{'tree' holds a borrow of 'node' and is returned [weavec-safe:escape]}}
}
Tree make(Node &root);
Tree b5() {
  Node node;
  return make(node); // expected-error {{'make(node)' holds a borrow of 'node' and is returned [weavec-safe:escape]}}
}
void c1(Node &node) { node.take(node); } // expected-error {{'node' is passed twice to 'take', which may change it [weavec-safe:call-alias]}}
void c2(Pool &pool) {
  Node *n = pool.at(1);
  n->take(*n); // expected-error {{'*n' points into 'pool', which 'take' may change through 'n' [weavec-safe:call-alias]}}
}
void c3(Pool &pool) {
  const std::vector<int> &uses = pool.at(1)->uses();
  pool.at(2)->add(1);
  (void)uses[0]; // expected-error {{'uses' points into 'pool', which 'at' may have changed [weavec-safe:stale-borrow]}}
}
} // namespace bad
