// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0068, amendment 14: what a callable captures of an object of an aliased class
// is asked about when a thread runs it, as anything that it captures is.

#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <weavec.h>
namespace threads {
class WEAVEC_ALIASED Node {
public:
  std::string name;
  void rename();
  std::vector<std::function<void()>> *on = nullptr;
  void spawn();
  void spawn2();
  void each(std::vector<std::jthread> &t);
  std::string title() const;
};
class Pool {
public:
  void submit(std::function<void()> WEAVEC_SENDS f);
};
class Plain {
public:
  void add(std::function<void()> WEAVEC_ESCAPES f);
};
void a(Node &n) {
  std::jthread t([&n] { n.rename(); });
  // expected-error@+1 {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  n.rename();
}
void b(Node &n) {
  std::jthread t([p = &n] { p->rename(); });
  // expected-error@+1 {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  n.rename();
}
void c(Node &n, Pool &p) {
  // expected-error@+1 {{'n' is captured by reference by a callable handed to a WEAVEC_SENDS parameter, which may run it on another thread after this function returns [weavec-safe:thread-send]}}
  p.submit([&n] { n.rename(); });
}
void d(Node *n, Pool &p) {
  // expected-error@+2 {{'n' is shared with a thread, and 'Node' is not safe to share [weavec-safe:thread-share]}}
  // expected-error@+1 {{'n' is a borrow, copied into a callable handed to a WEAVEC_SENDS parameter [weavec-safe:thread-send]}}
  p.submit([n] { n->rename(); });
}
void Node::spawn() {
  // expected-error@+1 {{'this' is shared with a thread, and 'threads::Node' is not safe to share [weavec-safe:thread-share]}}
  std::jthread t([this] { rename(); });
  rename();
}
void Node::spawn2() {
  // expected-error@+2 {{'this' is shared with a thread, and 'threads::Node' is not safe to share [weavec-safe:thread-share]}}
  // expected-error@+1 {{the thread 'std::thread([this] { this->rename(); })' is detached while it holds a reference to 'this object' [weavec-safe:escape]}}
  std::thread([this] { rename(); }).detach();
}
struct H {
  Node *n;
  void operator()() const { n->rename(); }
};
void e(Node &n) {
  // expected-error@+1 {{'H{&n}' is copied into a thread, and 'H' can be changed by two threads at once [weavec-safe:thread-send]}}
  std::jthread t(H{&n});
  n.rename();
}
void f(Node &n) {
  std::function<void()> g = [&n] { n.rename(); };
  // expected-error@+1 {{'std::move(g)' is a 'std::function<void ()>', which does not say what it captured, and is handed to a thread [weavec-safe:thread-send]}}
  std::jthread t(std::move(g));
  n.rename();
}
void g(Node &n) {
  auto r = std::async([&n] { n.rename(); });
  // expected-error@+1 {{'n' is used while the thread 'r' may be changing it [weavec-safe:thread-lent]}}
  n.rename();
}
void h(Node &n, Plain &p) {
  p.add([&n] { n.rename(); });
}
struct Job {
  std::function<void()> run;
};
void i(Node &n) {
  Job j{[&n] { n.rename(); }};
  // expected-error@+1 {{'j' is copied into a thread, and 'threads::Job' can be changed by two threads at once [weavec-safe:thread-send]}}
  std::jthread t([j = std::move(j)] { j.run(); });
  n.rename();
}
void Node::each(std::vector<std::jthread> &t) {
  // expected-error@+1 {{'this' is shared with a thread, and 'threads::Node' is not safe to share [weavec-safe:thread-share]}}
  t.emplace_back([this] { rename(); });
}
void k(std::shared_ptr<Node> n) {
  // expected-error@+1 {{'n' is copied into a thread, and 'threads::Node' can be changed by two threads at once [weavec-safe:thread-send]}}
  std::jthread t([n] { n->rename(); });
  n->rename();
}
void l(std::unique_ptr<Node> n) {
  Node *p = n.get();
  // expected-error@+2 {{'n' is copied into a thread, and 'std::unique_ptr<threads::Node>' can be changed by two threads at once [weavec-safe:thread-send]}}
  // expected-error@+1 {{'n' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  std::jthread t([n = std::move(n)] { n->rename(); });
  p->rename();
}
} // namespace threads
