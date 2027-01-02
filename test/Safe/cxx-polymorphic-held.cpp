// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
// expected-no-diagnostics
//
// RFC 0053, amendment 107: of a polymorphic object that a function was handed,
// what its class says is what a call through it may change.

#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

namespace scans {
struct Graph { std::vector<int> nodes; };
struct FileSystem {
  virtual ~FileSystem() = default;
  virtual long modified(int path) const = 0;
};
struct Scan1 { Scan1(const FileSystem &files) : files_(files) {} void visit(int id); int dirty() const; private: const FileSystem &files_; };
int a(const FileSystem &files) { Scan1 scan(files); scan.visit(1); return scan.dirty(); }
struct Scan2 { Scan2(FileSystem &files) : files_(files) {} void visit(int id); int dirty() const; private: FileSystem &files_; };
int b(FileSystem &files) { Scan2 scan(files); scan.visit(1); return scan.dirty(); }
struct Scan3 { Scan3(Graph &g, const FileSystem &files) : g_(g), files_(files) {} void visit(int id); int dirty() const; private: Graph &g_; const FileSystem &files_; };
int c(Graph &g, const FileSystem &files) { Scan3 scan(g, files); scan.visit(1); return scan.dirty(); }
struct Scan4 { Scan4(Graph &g) : g_(g) {} void visit(int id); int dirty() const; private: Graph &g_; };
int d(Graph &g) { Scan4 scan(g); scan.visit(1); return scan.dirty(); }
} // namespace scans

namespace find {
struct Scope { virtual ~Scope() = default; };
struct Node { std::string path; };
class Graph {
public:
  const Node *find(std::string_view path) const;
private:
  std::unique_ptr<Scope> root_;
  std::vector<std::unique_ptr<Node>> nodes_;
  std::map<std::string, Node *, std::less<>> by_path_;
};
std::vector<const Node *> all(const Graph &graph, const std::vector<std::string> &names) {
  std::vector<const Node *> targets;
  for (const std::string &name : names)
    if (const Node *node = graph.find(name))
      targets.push_back(node);
  return targets;
}
} // namespace find

namespace loop {
struct Edge;
struct Node { Edge *producer = nullptr; bool dirty = false; };
struct Rule { std::string_view name; };
struct Environment { virtual ~Environment() = default; };
struct Scope : Environment { const Scope *parent = nullptr; };
struct Edge {
  const Rule *rule = nullptr;
  std::unique_ptr<Scope> scope;
  std::vector<Node *> outputs;
  bool is_phony() const { return rule->name == "phony"; }
};
void mark(Edge &edge) {
  for (Node *output : edge.outputs)
    if (edge.is_phony())
      output->dirty = true;
}
} // namespace loop

namespace twice {
struct Graph { std::vector<int> nodes; };
class FileSystem {
public:
  virtual ~FileSystem() = default;
  virtual std::optional<long> modified(std::string_view path) const = 0;
};
class Scan {
public:
  Scan(Graph &graph, const FileSystem &files) : graph_(graph), files_(files) {}
  void visit(int id);
  std::vector<int> dirty() const;
private:
  Graph &graph_;
  const FileSystem &files_;
};
std::vector<int> scan_all(Graph &graph, const FileSystem &files) {
  Scan scan(graph, files);
  scan.visit(1);
  return scan.dirty();
}
} // namespace twice

namespace walk {
struct Edge { std::vector<int> inputs; };
struct Graph { std::vector<Edge> edges; };
class Writer {
public:
  Writer(const Graph &graph, std::ostream &out) : graph_(graph), out_(out) {}
  void add(int node) {
    if (!seen_.insert(node).second)
      return;
    out_ << node << '\n';
    for (const int input : graph_.edges.at(node).inputs)
      add(input);
  }
private:
  const Graph &graph_;
  std::ostream &out_;
  std::set<int> seen_;
};
} // namespace walk

namespace list {
class Observer {
public:
  virtual ~Observer() = default;
  virtual void finished(int id) = 0;
};
std::unique_ptr<Observer> make(std::ostream &out WEAVEC_LIFETIMEBOUND);
class ObserverList : public Observer {
public:
  void add(std::unique_ptr<Observer> observer) { all_.push_back(std::move(observer)); }
  void finished(int id) override { for (const auto &each : all_) each->finished(id); }
private:
  std::vector<std::unique_ptr<Observer>> all_;
};
class Builder {
public:
  explicit Builder(Observer &observer) : observer_(observer) {}
  int build();
private:
  Observer &observer_;
};
int run(std::ostream &out) {
  ObserverList observers;
  observers.add(make(out));
  Builder builder(observers);
  return builder.build();
}
} // namespace list
