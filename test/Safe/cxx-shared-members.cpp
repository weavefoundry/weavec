// RFC 0046 amendment 38: a class that locks its members is shareable whatever
// nothing in the unit has made yet of their types (the pairs of a map), and
// when it derives from std::enable_shared_from_this and keeps callables.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class A : public std::enable_shared_from_this<A> {
public:
  void run(int n);

private:
  std::mutex m;
  std::vector<std::string> v;
};
class B : public std::enable_shared_from_this<B> {
public:
  void run(int n);

private:
  std::mutex m;
  std::vector<std::function<void()>> v;
};
class C {
public:
  void run(int n);

private:
  std::mutex m;
  std::vector<std::function<void()>> v;
};
class D : public std::enable_shared_from_this<D> {
public:
  void run(int n);
  std::vector<std::string> v;
};
void ok31(std::shared_ptr<A> e) { e->run(1); }
void ok32(std::shared_ptr<B> e) { e->run(1); }
void ok33(std::shared_ptr<C> e) { e->run(1); }
void no34(std::shared_ptr<D> e) { e->run(1); } // expected-error {{'e' is reached through a 'std::shared_ptr', and 'run' may change what it owns [weavec-safe:owner-path]}}
void ok35(std::shared_ptr<B> e) {
  std::thread t([e] { e->run(1); });
  t.join();
}
void no36(std::shared_ptr<D> e) {
  std::thread t([e] { e->run(1); }); // expected-error {{'e' is copied into a thread, and 'D' can be changed by two threads at once [weavec-safe:thread-send]}} expected-error {{'e' is reached through a 'std::shared_ptr', and 'run' may change what it owns [weavec-safe:owner-path]}}
  t.join();
}
class A6 {
public:
  void run(const std::string &n);

private:
  std::mutex m;
  std::map<std::string, std::string> k;
};
class A7 {
public:
  void run(const std::string &n);

private:
  std::mutex m;
  std::map<std::string, std::vector<std::string>> k;
};
struct N {
  std::vector<std::string> d;
  int w = 0;
};
struct M {
  std::string d;
  int w = 0;
};
struct O {
  std::vector<std::string> d;
};
class A8 {
public:
  void run(const std::string &n);

private:
  std::mutex m;
  std::map<std::string, N> k;
};
class A9 {
public:
  void run(const std::string &n);

private:
  std::mutex m;
  std::map<std::string, M> k;
};
class A10 {
public:
  void run(const std::string &n);

private:
  std::mutex m;
  std::vector<N> k;
};
class A11 {
public:
  void run(const std::string &n);

private:
  std::mutex m;
  std::vector<O> k;
};
void ok6(std::shared_ptr<A6> e, std::string s) { e->run(s); }
void ok7(std::shared_ptr<A7> e, std::string s) { e->run(s); }
void ok8(std::shared_ptr<A8> e, std::string s) { e->run(s); }
void ok9(std::shared_ptr<A9> e, std::string s) { e->run(s); }
void ok10(std::shared_ptr<A10> e, std::string s) { e->run(s); }
void ok11(std::shared_ptr<A11> e, std::string s) { e->run(s); }
class B1 {
public:
  void run(const std::string &n);

private:
  std::mutex m;
  std::map<std::string, std::shared_ptr<std::string>> k;
};
class B2 {
public:
  void run(const std::string &n);

private:
  std::mutex m;
  std::map<std::string, const char *> k;
};
class B3 {
public:
  void run(const std::string &n);

private:
  std::mutex m;
  std::map<std::string, std::string *> k;
};
class B4 {
public:
  void run(const std::string &n);

private:
  std::mutex m;
  std::map<std::string, std::string_view> k;
};
class B5 {
public:
  void run(const std::string &n);

private:
  std::mutex m;
  std::map<std::string, std::vector<std::vector<int>>> k;
};
void no12(std::shared_ptr<B1> e, std::string s) { e->run(s); } // expected-error {{'e' is reached through a 'std::shared_ptr', and 'run' may change what it owns [weavec-safe:owner-path]}}
void no14(std::shared_ptr<B3> e, std::string s) { e->run(s); } // expected-error {{'e' is reached through a 'std::shared_ptr', and 'run' may change what it owns [weavec-safe:owner-path]}}
void no15(std::shared_ptr<B4> e, std::string s) { e->run(s); } // expected-error {{'e' is reached through a 'std::shared_ptr', and 'run' may change what it owns [weavec-safe:owner-path]}}
void ok16(std::shared_ptr<B5> e, std::string s) { e->run(s); }
class A2 {
public:
  void run(int n);

private:
  std::mutex m;
  std::condition_variable c;
  int k = 0;
};
class A3 {
public:
  struct Node {
    std::vector<std::string> d;
    int w = 0;
  };
  void run(int n);

private:
  std::mutex m;
  std::map<std::string, Node> k;
};
class A4 {
public:
  struct Node {
    std::function<void()> w;
  };
  void run(int n);

private:
  std::mutex m;
  std::map<std::string, Node> k;
};
void ok2(std::shared_ptr<A2> e) { e->run(1); }
void ok3(std::shared_ptr<A3> e) { e->run(1); }
void ok4(std::shared_ptr<A4> e) { e->run(1); }
