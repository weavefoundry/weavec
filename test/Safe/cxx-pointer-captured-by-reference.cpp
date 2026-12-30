// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 199: a lambda that captures a pointer by reference, which
// is itself a reference to one (`for (auto &node : nodes)`).
#include <map>
#include <string>
#include <vector>
struct Node { std::string name; int sum; };
void t1(std::map<std::string, Node> &m) { for (auto &[k, n] : m) { auto f = [&n] { n.name += "a"; }; f(); } }
void t2(std::map<std::string, Node> &m) { for (auto &[k, n] : m) { auto f = [&n, &k] { n.name = k; }; f(); } }
void t3(std::vector<Node *> &v) { for (auto &n : v) { auto f = [&n] { n->sum = 1; }; f(); } }
void t4(Node *&n) { auto f = [&n] { n->sum = 1; }; f(); }
void t5(std::vector<Node *> &v) { Node *n = v[0]; auto f = [&n] { n = nullptr; }; f(); }
int t6(std::vector<Node> &v) { Node *n = &v[0]; const int &s = n->sum; auto f = [&n, &v] { v.clear(); n = nullptr; }; f(); return s; } // expected-error {{'s' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
