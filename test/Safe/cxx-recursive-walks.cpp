// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 154: a function whose body changes nothing that it is
// given leaves its arguments as they are, also one that calls itself.
#include <weavec.h>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Walks that call themselves, as compilers and trees have them.
struct Expr { std::string name; std::vector<std::unique_ptr<Expr>> args; int type = 0; };
class Checker {
public:
  int check(Expr &e) {
    for (auto &a : e.args) check(*a);
    if (e.name.empty()) errors_.push_back("empty");
    e.type = static_cast<int>(e.args.size());
    return e.type;
  }
  void rename(Expr &e, const std::string &to) {
    for (auto &a : e.args) rename(*a, to);
    e.name = to;
  }
  void prune(Expr &e) {
    std::erase_if(e.args, [](const auto &a) { return a->name.empty(); });
    for (auto &a : e.args) prune(*a);
  }
  bool visit(Expr &e, std::map<std::string, int> &seen) {
    const std::string &name = e.name;
    for (auto &a : e.args) if (!visit(*a, seen)) return false;
    return ++seen[name] < 10;
  }
private:
  std::vector<std::string> errors_;
};
class Graph {
public:
  int add(int from) { edges_.push_back({from}); return static_cast<int>(edges_.size()) - 1; }
  void dfs(int at, std::vector<int> &order) {
    if (seen_[at]) return;
    seen_[at] = true;
    for (int to : edges_[at]) dfs(to, order);
    order.push_back(at);
  }
  void grow(int at) { for (int to : edges_[at]) { add(to); } } // expected-error {{the loop over 'this->edges_[at]' continues after 'add' may have changed 'edges_' [weavec-safe:stale-borrow]}}
  void growDeep(int at, int d) { for (int to : edges_[at]) { if (d) growDeep(to, d - 1); else add(to); } } // expected-error {{the loop over 'this->edges_[at]' continues after 'add' may have changed 'edges_' [weavec-safe:stale-borrow]}}
private:
  std::vector<std::vector<int>> edges_;
  std::vector<bool> seen_;
};

// A pass of a compiler: the tree's children, while each block is changed.
struct Block;
struct WEAVEC_ALIASED Instruction { int op = 0; std::vector<Instruction *> operands; };
struct WEAVEC_ALIASED Block {
  std::vector<std::unique_ptr<Instruction>> instructions;
  std::vector<Block *> successors;
};
class DominatorTree {
public:
  const std::vector<Block *> &children(const Block *b) const { return children_.at(b); }
private:
  std::unordered_map<const Block *, std::vector<Block *>> children_;
};
class Numbering {
public:
  explicit Numbering(const DominatorTree &tree) : tree_(tree) {}
  void visit(Block &block) {
    for (auto &i : block.instructions) table_[i->op].push_back(i.get());
    for (Block *child : tree_.children(&block)) visit(*child);
  }
private:
  const DominatorTree &tree_;
  std::unordered_map<int, std::vector<Instruction *>> table_;
};

// What the callee changes still ends what the caller borrowed.
struct Node { std::string name; std::vector<std::unique_ptr<Node>> kids; };
static void clearName(Node &n) { n.name.clear(); }
static void indirect(Node &n) { clearName(n); }
static void byAlias(Node &n) { auto &s = n.name; s += "x"; }
static void byRec(Node &n, int d) { if (d == 0) { n.name = "z"; return; } byRec(n, d - 1); }
static void mutualB(Node &n, int d);
static void mutualA(Node &n, int d) { if (d > 0) mutualB(n, d - 1); }
static void mutualB(Node &n, int d) { if (d > 0) mutualA(n, d - 1); else n.name = "q"; }
static std::size_t reads(Node &n) {
  std::size_t s = n.name.size();
  for (auto &k : n.kids) s += reads(*k);
  return s;
}
std::size_t t1(Node &a) { std::string_view v = a.name; clearName(a); return v.size(); } // expected-error {{'v' was taken from 'a' before the call to 'clearName', which may change what 'a' owns [weavec-safe:stale-borrow]}}
std::size_t t2(Node &a) { std::string_view v = a.name; indirect(a); return v.size(); } // expected-error {{'v' was taken from 'a' before the call to 'indirect', which may change what 'a' owns [weavec-safe:stale-borrow]}}
std::size_t t3(Node &a) { std::string_view v = a.name; byAlias(a); return v.size(); } // expected-error {{'v' was taken from 'a' before the call to 'byAlias', which may change what 'a' owns [weavec-safe:stale-borrow]}}
std::size_t t4(Node &a) { std::string_view v = a.name; byRec(a, 3); return v.size(); } // expected-error {{'v' was taken from 'a' before the call to 'byRec', which may change what 'a' owns [weavec-safe:stale-borrow]}}
std::size_t t5(Node &a) { std::string_view v = a.name; mutualA(a, 3); return v.size(); } // expected-error {{'v' was taken from 'a' before the call to 'mutualA', which may change what 'a' owns [weavec-safe:stale-borrow]}}
std::size_t t6(Node &a) { std::string_view v = a.name; std::size_t s = reads(a); return s + v.size(); }
