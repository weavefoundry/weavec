// RFC 0046 amendment 26: a borrow of a 'thread_local' leaves a function only as
// a reference or a pointer that is not 'const', to an object that is not safe to
// share; it is stored in nothing that outlives the function, and no thread hands
// one back.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>
thread_local std::string buffer;
thread_local std::vector<int> scratch;
struct Global {
  static inline thread_local std::string s;
};
struct View {
  std::string_view v;
};
std::mt19937 &rng() {
  thread_local std::mt19937 r{std::random_device{}()};
  return r;
}
std::string &mine() {
  return buffer;
}
std::string &again() {
  return mine();
}
std::string *pointer() {
  return &buffer;
}
std::string name() {
  return buffer;
}
std::size_t length() {
  return buffer.size();
}
std::string_view kind(int k) {
  return k == 0 ? "a" : "b";
}

int kept1() {
  rng().discard(1);
  return (int)rng()();
}

int kept2() {
  std::string_view n = mine();
  return (int)n.size();
}

int kept3() {
  std::string label;
  {
    std::jthread t([&] { label = mine(); });
  }
  return (int)label.size();
}

int kept4() {
  return (int)std::async([] { return std::string(mine()); }).get().size();
}

int kept5() {
  std::string_view last;
  auto f = [&] { last = kind(1); };
  f();
  return (int)last.size();
}

int kept7() {
  std::string_view last;
  {
    std::jthread t([&] { last = "literal"; });
  }
  return (int)last.size();
}

int kept8() {
  std::vector<int> &s = scratch;
  s.clear();
  s.push_back(1);
  return s[0];
}

int kept9() {
  std::string *p = pointer();
  p->clear();
  p->append("a");
  return (int)p->size();
}

int kept10() {
  std::string &s = mine();
  s = "a";
  std::string_view v = s;
  std::vector<std::string_view> all;
  all.push_back(v);
  return (int)all.size();
}

int kept11() {
  int n = 0;
  auto pick = [&n]() -> int & { return n; };
  pick() = 2;
  return n;
}
std::string_view ended1() {
  return buffer; // expected-error {{a borrow of 'buffer', which is thread_local, is returned, and its type 'std::string_view' does not show it [weavec-safe:escape]}}
}
const std::string &ended2() {
  return buffer; // expected-error {{a borrow of 'buffer', which is thread_local, is returned, and its type 'std::string' does not show it [weavec-safe:escape]}}
}
const std::string *ended3() {
  return &buffer; // expected-error {{a borrow of 'buffer', which is thread_local, is returned, and its type 'const std::string *' does not show it [weavec-safe:escape]}}
}
std::string_view ended4() {
  return mine(); // expected-error {{a borrow of what may be a 'thread_local' is returned, and its type 'std::string_view' does not show it [weavec-safe:escape]}}
}
std::string_view ended5(std::string_view a) {
  return a.empty() ? std::string_view(buffer) : a; // expected-error {{a borrow of 'buffer', which is thread_local, is returned, and callers read it as a borrow of what they pass [weavec-safe:escape]}}
}
std::string &ended6(std::string &a) {
  return a.empty() ? buffer : a; // expected-error {{a borrow of 'buffer', which is thread_local, is returned, and callers read it as a borrow of what they pass [weavec-safe:escape]}}
}
View ended7() {
  return {buffer}; // expected-error {{a borrow of 'buffer', which is thread_local, is returned, and its type 'View' does not show it [weavec-safe:escape]}}
}
View ended8() {
  return View{mine()}; // expected-error {{a borrow of what may be a 'thread_local' is returned, and its type 'View' does not show it [weavec-safe:escape]}}
}
struct Pool {
  std::string s;
  std::string &get() { return s.empty() ? buffer : s; } // expected-error {{a borrow of 'buffer', which is thread_local, is returned, and callers read it as a borrow of what they pass [weavec-safe:escape]}}
};
std::function<std::size_t()> ended9() {
  std::string &s = mine();
  return [&s] { return s.size(); }; // expected-error {{the callable that is returned captures a global by reference, and its type does not show it [weavec-safe:escape]}}
}
std::vector<std::string_view> ended10() {
  std::vector<std::string_view> all;
  all.push_back(buffer);
  return all; // expected-error {{a borrow of 'buffer', which is thread_local, is returned, and its type 'std::vector<std::string_view>' does not show it [weavec-safe:escape]}}
}

void ended11(std::string_view &out) {
  out = buffer; // expected-error {{a borrow of 'buffer', which is thread_local, is stored in 'out', which may outlive the thread or see it change [weavec-safe:escape]}}
}

void ended12(View &out) {
  out.v = mine(); // expected-error {{a borrow of what may be a 'thread_local' is stored in 'out.v', which may outlive the thread or see it change [weavec-safe:escape]}}
}

void ended13(std::vector<const std::string *> &out) {
  out.push_back(&buffer); // expected-error {{'buffer' is thread_local, and its address is kept by 'push_back' [weavec-safe:escape]}} expected-error {{a borrow of 'buffer', which is thread_local, is stored in 'out', which may outlive the thread or see it change [weavec-safe:escape]}}
}
struct Keep {
  std::string_view v;
  void set() { v = buffer; } // expected-error {{a borrow of 'buffer', which is thread_local, is stored in 'this->v', which may outlive the thread or see it change [weavec-safe:escape]}}
};
struct Made {
  std::string_view v;
  Made() : v(buffer) {} // expected-error {{a borrow of 'buffer', which is thread_local, is stored in 'v', which may outlive the thread or see it change [weavec-safe:escape]}}
};
struct Held {
  std::string_view v = mine(); // expected-error {{'v' would keep a borrow of a global, which may change or end before it [weavec-safe:escape]}}
};

int ended14() {
  std::string_view last;
  {
    std::jthread t([&] { last = buffer; }); // expected-error {{a borrow of 'buffer', which is thread_local, is stored in 'last', which may outlive the thread or see it change [weavec-safe:escape]}}
  }
  return (int)last.size();
}

int ended15() {
  std::string_view last;
  {
    std::jthread t([&] { last = Global::s; }); // expected-error {{a borrow of 's', which is thread_local, is stored in 'last', which may outlive the thread or see it change [weavec-safe:escape]}}
  }
  return (int)last.size();
}

int ended16() {
  return (int)std::async([]() -> std::string_view { return buffer; }) // expected-error {{a borrow of 'buffer', which is thread_local, is returned, and its type 'std::string_view' does not show it [weavec-safe:escape]}}
      .get()
      .size();
}

int ended17() {
  std::string_view last;
  {
    std::jthread t([&] {
      std::string_view n = mine();
      last = n; // expected-error {{a borrow of what may be a 'thread_local' is stored in 'last', which may outlive the thread or see it change [weavec-safe:escape]}}
    });
  }
  return (int)last.size();
}

int ended18() {
  std::vector<std::string_view> all;
  {
    std::jthread t([&] { all.push_back(mine()); }); // expected-error {{a borrow of what may be a 'thread_local' is stored in 'all', which may outlive the thread or see it change [weavec-safe:escape]}}
  }
  return (int)all[0].size();
}

int ended19() {
  const std::string *p = nullptr;
  {
    std::jthread t([&] { p = &buffer; }); // expected-error {{a borrow of 'buffer', which is thread_local, is stored in 'p', which may outlive the thread or see it change [weavec-safe:escape]}}
  }
  return (int)p->size();
}

int ended20() {
  std::promise<std::string_view> p;
  auto f = p.get_future();
  {
    std::jthread t([&p] { p.set_value(mine()); }); // expected-error {{a borrow of what may be a 'thread_local' is stored in 'p', which may outlive the thread or see it change [weavec-safe:escape]}}
  }
  return (int)f.get().size(); // expected-error {{'f' was taken from 'p' before the call to 'jthread', which may call the lambda, which changes 'p' [weavec-safe:stale-borrow]}}
}

int ended21() {
  std::optional<std::string_view> last;
  {
    std::jthread t([&] { last = mine(); }); // expected-error {{a borrow of what may be a 'thread_local' is stored in 'last', which may outlive the thread or see it change [weavec-safe:escape]}}
  }
  return (int)last->size();
}

int ended22() {
  View last;
  {
    std::jthread t([&] { last.v = mine(); }); // expected-error {{a borrow of what may be a 'thread_local' is stored in 'last.v', which may outlive the thread or see it change [weavec-safe:escape]}}
  }
  return (int)last.v.size();
}

int ended23() {
  std::string &s = std::async([]() -> std::string & { return buffer; }).get(); // expected-error {{what the thread returns, 'std::string', may refer to a 'thread_local' of its own [weavec-safe:thread-send]}}
  return (int)s.size(); // expected-error {{'s' points into a temporary 'std::future<std::string &>', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}

int ended24() {
  std::string &s = std::async(mine).get(); // expected-error {{what the thread returns, 'std::string', may refer to a 'thread_local' of its own [weavec-safe:thread-send]}}
  return (int)s.size(); // expected-error {{'s' points into a temporary 'std::future<std::string &>', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}

int ended25() {
  std::string *s = std::async(pointer).get(); // expected-error {{what the thread returns, 'std::string *', may refer to a 'thread_local' of its own [weavec-safe:thread-send]}}
  return (int)s->size(); // expected-error {{'s' points into a temporary 'std::future<std::string *>', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}

int ended26() {
  std::packaged_task<std::string &()> task(mine);
  auto f = task.get_future();
  {
    std::jthread t(std::move(task));
  }
  return (int)f.get().size(); // expected-error {{'f' points into 'task', which was moved [weavec-safe:stale-borrow]}}
}

int ended27() {
  std::promise<std::string &> p;
  auto f = p.get_future();
  {
    std::jthread t([&p] { p.set_value(mine()); }); // expected-error {{a borrow of what may be a 'thread_local' is stored in 'p', which may outlive the thread or see it change [weavec-safe:escape]}}
  }
  return (int)f.get().size(); // expected-error {{'f' was taken from 'p' before the call to 'jthread', which may call the lambda, which changes 'p' [weavec-safe:stale-borrow]}}
}

int ended28() {
  std::vector<int> *p = &scratch;
  {
    std::jthread t([p] { p->push_back(1); }); // expected-error {{'p' is shared with a thread, and 'std::vector<int>' is not safe to share [weavec-safe:thread-share]}}
  }
  return 0;
}

int ended29() {
  std::string_view n = mine();
  {
    std::jthread t([n] { return n.size(); }); // expected-error {{'n' is shared with a thread, and 'std::string_view' is not safe to share [weavec-safe:thread-share]}}
  }
  return 0;
}

int ended30() {
  std::string *n = pointer();
  {
    std::jthread t([n] { n->clear(); }); // expected-error {{'n' is shared with a thread, and 'std::string' is not safe to share [weavec-safe:thread-share]}}
  }
  return 0;
}

int ended31() {
  const std::string &s = mine();
  {
    std::jthread t([&s] { return s.size(); }); // expected-error {{'s' is shared with a thread, and 'std::string' is not safe to share [weavec-safe:thread-share]}}
  }
  return 0;
}

int ended32() {
  std::atomic<const std::string *> p{nullptr};
  {
    std::jthread t([&p] { p = &buffer; }); // expected-error {{'buffer' is thread_local, and its address is kept by 'operator=' [weavec-safe:escape]}} expected-error {{a borrow of 'buffer', which is thread_local, is stored in 'p', which may outlive the thread or see it change [weavec-safe:escape]}}
  }
  return (int)p.load()->size();
}

int ended33() {
  std::string *p = nullptr;
  {
    std::jthread t([&] { p = pointer(); }); // expected-error {{a borrow of what may be a 'thread_local' is stored in 'p', which may outlive the thread or see it change [weavec-safe:escape]}}
  }
  return (int)p->size();
}

int ended34() {
  std::string_view v;
  {
    std::jthread t([&] { v = std::string_view(mine()).substr(1); }); // expected-error {{a borrow of what may be a 'thread_local' is stored in 'v', which may outlive the thread or see it change [weavec-safe:escape]}}
  }
  return (int)v.size();
}

int ended35() {
  std::string_view v;
  {
    std::jthread t([&] {
      auto set = [&](std::string_view s) { v = s; };
      set(mine()); // expected-error {{a borrow of what may be a 'thread_local' is stored in 'v', which may outlive the thread or see it change [weavec-safe:escape]}}
    });
  }
  return (int)v.size();
}
template <typename T>
void put(T &out, T in) {
  out = in;
}

int ended36() {
  std::string_view v;
  {
    std::jthread t([&] { put<std::string_view>(v, mine()); }); // expected-error {{a borrow of what may be a 'thread_local' is stored in 'v', which may outlive the thread or see it change [weavec-safe:escape]}}
  }
  return (int)v.size();
}

int ended37() {
  try {
    std::async([] { throw std::string_view(buffer); }).get(); // expected-error {{the exception holds a borrow of the global 'buffer', which may not live where it is caught [weavec-safe:escape]}}
  } catch (std::string_view v) {
    return (int)v.size();
  }
  return 0;
}

int ended39() {
  std::string_view v;
  {
    std::jthread t([&] {
      std::string_view w = mine();
      std::swap(v, w); // expected-error {{a borrow of what may be a 'thread_local' is stored in 'v', which may outlive the thread or see it change [weavec-safe:escape]}}
    });
  }
  return (int)v.size();
}

int ended40() {
  std::string_view v;
  {
    std::jthread t([&] {
      std::string_view w = mine();
      w.swap(v); // expected-error {{a borrow of what may be a 'thread_local' is stored in 'v', which may outlive the thread or see it change [weavec-safe:escape]}}
    });
  }
  return (int)v.size();
}
