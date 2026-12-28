// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 158: `std::get` of a `const` object, which a structured
// binding calls, gives access, and changes nothing that the object leads to.
// expected-no-diagnostics
#include <functional>
#include <map>
#include <memory>
#include <vector>

class Disk {};
class Storage {
 public:
  explicit Storage(Disk& disk) : disk_(disk) {}

 private:
  Disk& disk_;
  std::vector<std::function<void()>> waiting_;
};
class Node {
 public:
  explicit Node(Disk& disk);
  Node(const Node&) = delete;
  Node& operator=(const Node&) = delete;
  bool is_leader() const { return leader_; }
 private:
  Storage storage_;
  bool leader_ = false;
};
class Cluster {
 public:
  const Node* leader() const {
    const Node* newest = nullptr;
    for (const auto& [id, node] : nodes_)
      if (node->is_leader()) newest = node.get();
    return newest;
  }
 private:
  std::map<int, std::unique_ptr<Node>> nodes_;
};
