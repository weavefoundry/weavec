// RFC 0073 §9: what a coroutine borrows from an object of a WEAVEC_ALIASED class
// is held while it calls (RFC 0062, RFC 0068 amendment 5), as a function's is.
// RUN: %weavec_cxx -std=c++20 -g -O2 -fweavec-safe %s -o %t.s2 && %t.s2 | FileCheck %s
// CHECK: called 0
// CHECK: resumed 0
#include <weavec.h>
#include <weavec/task.h>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>
struct Tag { long a = 1, b = 2, c = 3; };
struct WEAVEC_ALIASED Node { std::unique_ptr<Tag> tag; Node *peer = nullptr; };
struct Tree { std::vector<std::unique_ptr<Node>> nodes; };
[[gnu::noinline]] void touch(Node &n) {
  Node *p = n.peer;
  p->tag = std::make_unique<Tag>();
  p->tag = std::make_unique<Tag>();
  p->tag->a = 9;
}
[[gnu::noinline]] long plain(Node &n) { Tag &t = *n.tag; touch(n); return t.a; }
weavec::task<long> co(Node &n) { co_await weavec::yield(); Tag &t = *n.tag; touch(n); co_return t.a; }
int main() {
  Node n; n.tag = std::make_unique<Tag>(); n.peer = &n;
  std::printf("called %ld\n", plain(n));
  n.tag = std::make_unique<Tag>();
  std::printf("resumed %ld\n", weavec::run(co(n)));
}
