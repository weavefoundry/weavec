// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 219: a function that copies a callable out of an object
// that it is given by reference is an error where its callers do not see its
// body: a virtual one, one given to a pointer, a 'std::function' or a template.
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
namespace w124 {
class Document {
public:
  using Listener = std::function<void(const std::string &)>;
  void insert(std::string s) { shapes_.push_back(s); for (const Listener &l : listeners_) l(s); }
  void listen(Listener l) { listeners_.push_back(std::move(l)); }
  std::vector<std::string> shapes_;
private:
  std::vector<Listener> listeners_;
};
class Command {
public:
  virtual ~Command() = default;
  virtual bool apply(Document &document) = 0;
  virtual void revert(Document &document) = 0;
};
class Add final : public Command {
public:
  explicit Add(std::string s) : s_(std::move(s)) {}
  bool apply(Document &document) override { document.insert(s_); return true; }
  void revert(Document &document) override { document.shapes_.pop_back(); }
private:
  std::string s_;
};
class History {
public:
  bool run(Document &document, std::unique_ptr<Command> command) {
    if (!command->apply(document)) return false;
    done_.push_back(std::move(command));
    return true;
  }
  bool undo(Document &document) {
    if (done_.empty()) return false;
    done_.back()->revert(document);
    done_.pop_back();
    return true;
  }
private:
  std::deque<std::unique_ptr<Command>> done_;
};
void a() {
  Document document;
  History history;
  history.run(document, std::make_unique<Add>("sun"));
  history.run(document, std::make_unique<Add>("sun"));
  history.undo(document);
}
void b() {
  Document document;
  std::vector<std::string> events;
  document.listen([&events](const std::string &e) { events.push_back(e); });
  History history;
  history.run(document, std::make_unique<Add>("sun"));
  history.undo(document);
}
void c() {
  Document document;
  std::vector<std::string> events;
  document.listen([&events](const std::string &e) { events.push_back(e); });
  auto x = std::make_unique<Add>("sun");
  x->apply(document);
  x->revert(document);
}
void d() {
  Document document;
  History history;
  const auto print = [&] { document.insert("x"); history.undo(document); };
  history.run(document, std::make_unique<Add>("sun"));
  print();
  history.undo(document);
  print();
}
} // namespace w124
namespace w125 {
struct Doc { std::vector<std::function<void()>> ls; std::vector<std::string> names; };
struct Cmd { virtual ~Cmd() = default; virtual void apply(Doc &d) = 0; };
struct Hist {
  std::vector<std::unique_ptr<Cmd>> done;
  void r1(Doc &d, std::unique_ptr<Cmd> c) { c->apply(d); }
  void r2(Doc &d, std::unique_ptr<Cmd> c) { done.push_back(std::move(c)); }
  void r3(Doc &d) { done.back()->apply(d); }
  void r4(Doc &d, Cmd &c) { c.apply(d); }
};
void f1(Doc &d, Cmd &c) { c.apply(d); }
void f2(Doc &d, std::unique_ptr<Cmd> c) { c->apply(d); }
void f3(Doc &d, Cmd &c);
#define P Doc d; int n = 0; d.ls.push_back([&n] { ++n; });
void a1(std::unique_ptr<Cmd> c) { P Hist h; h.r1(d, std::move(c)); }
void a2(std::unique_ptr<Cmd> c) { P Hist h; h.r2(d, std::move(c)); }
void a3(std::unique_ptr<Cmd> c) { P Hist h; h.r3(d); }
void a4(std::unique_ptr<Cmd> c) { P Hist h; h.r4(d, *c); }
void a5(std::unique_ptr<Cmd> c) { P f1(d, *c); }
void a6(std::unique_ptr<Cmd> c) { P f2(d, std::move(c)); }
void a7(std::unique_ptr<Cmd> c) { P f3(d, *c); } // expected-error {{'d' holds a callable that uses 'n', and 'f3' may keep a copy of it [weavec-safe:escape]}}
void a8(std::unique_ptr<Cmd> c) { P c->apply(d); }
} // namespace w125
namespace w126 {
using Fn = std::function<void()>;
struct Doc { std::vector<Fn> ls; };
struct Sink { std::vector<Fn> ls; };
static void keep(const Doc &d, Sink &s) { s.ls.push_back(d.ls[0]); }
static void direct(Sink &s) { int n = 0; Doc d; d.ls.push_back([&n] { ++n; }); keep(d, s); } // expected-error {{'d' holds a callable that uses 'n', and 'keep' may keep a copy of it [weavec-safe:escape]}}
static void pointer(Sink &s) { int n = 0; Doc d; d.ls.push_back([&n] { ++n; }); void (*p)(const Doc &, Sink &) = keep; p(d, s); } // expected-error {{'keep' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
static void given(void (*p)(const Doc &, Sink &), Sink &s) { int n = 0; Doc d; d.ls.push_back([&n] { ++n; }); p(d, s); }
static void caller(Sink &s) { given(keep, s); } // expected-error {{'keep' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
static void erased(const std::function<void(const Doc &)> &f) { int n = 0; Doc d; d.ls.push_back([&n] { ++n; }); f(d); }
static void caller2(Sink &s) { erased([&s](const Doc &d) { s.ls.push_back(d.ls[0]); }); } // expected-error {{the lambda keeps its parameter 1, and nothing that calls it through 'std::function<void (const w126::Doc &)>' sees that [weavec-safe:escape]}}
template <class F> void templ(F f) { int n = 0; Doc d; d.ls.push_back([&n] { ++n; }); f(d); } // expected-error {{'d' holds a callable that uses 'n', and the lambda may keep a copy of it [weavec-safe:escape]}}
static void caller3(Sink &s) { templ([&s](const Doc &d) { s.ls.push_back(d.ls[0]); }); }
struct V { virtual ~V() = default; virtual void go(const Doc &d) = 0; };
struct K : V { Sink s; void go(const Doc &d) override { s.ls.push_back(d.ls[0]); } }; // expected-error {{a callable that 'd' holds is copied here and kept, and 'w126::K::go', which is virtual, does not say so [weavec-safe:escape]}}
struct K2 : V { std::vector<Doc> s; void go(const Doc &d) override { s.push_back(d); } }; // expected-error {{a callable that 'd' holds is copied here and kept, and 'w126::K2::go', which is virtual, does not say so [weavec-safe:escape]}}
struct K3 : V { void go(const Doc &d) override { for (const Fn &f : d.ls) f(); } };
struct K4 : V { void go(const Doc &d) override { Doc c = d; c.ls[0](); } };
static void v(V &x) { int n = 0; Doc d; d.ls.push_back([&n] { ++n; }); x.go(d); }
struct VE { virtual ~VE() = default; virtual void go(const Doc &WEAVEC_ESCAPES d) = 0; };
struct KE : VE { Sink s; void go(const Doc &WEAVEC_ESCAPES d) override { s.ls.push_back(d.ls[0]); } };
static void ve(VE &x) { int n = 0; Doc d; d.ls.push_back([&n] { ++n; }); x.go(d); } // expected-error {{'d' holds a callable that uses 'n', and 'go' may keep a copy of it [weavec-safe:escape]}}
static void moves(Doc &d, Sink &s) { s.ls = std::move(d.ls); } // expected-error {{'d.ls' is left moved when the function returns [weavec-safe:owner-moved]}}
static void m(Sink &s) { int n = 0; Doc d; d.ls.push_back([&n] { ++n; }); moves(d, s); } // expected-error {{'d' holds a callable that uses 'n', and 'moves' may keep a copy of it [weavec-safe:escape]}}
struct KM : V { Sink s; Doc *o; void go(const Doc &d) override { Sink &t = s; for (const Fn &f : d.ls) t.ls.push_back(f); } }; // expected-error {{a callable that 'd' holds is copied here and kept, and 'w126::KM::go', which is virtual, does not say so [weavec-safe:escape]}}
} // namespace w126
namespace w127 {
using Fn = std::function<void()>;
struct Doc { std::vector<Fn> ls; };
struct Sink { std::vector<Fn> ls; };
static void erased(const std::function<void(const Doc &)> &f) { Doc d; f(d); }
static void caller2(Sink &s) { erased([&s](const Doc &d) { s.ls.push_back(d.ls[0]); }); } // expected-error {{the lambda keeps its parameter 1, and nothing that calls it through 'std::function<void (const w127::Doc &)>' sees that [weavec-safe:escape]}}
static void caller4(Sink &s) { std::function<void(const Doc &)> f = [&s](const Doc &d) { s.ls.push_back(d.ls[0]); }; erased(f); } // expected-error {{the lambda keeps its parameter 1, and nothing that calls it through 'std::function<void (const w127::Doc &)>' sees that [weavec-safe:escape]}}
static void caller5(Sink &s) { auto l = [&s](const Doc &d) { s.ls.push_back(d.ls[0]); }; erased(l); } // expected-error {{the lambda keeps its parameter 1, and nothing that calls it through 'std::function<void (const w127::Doc &)>' sees that [weavec-safe:escape]}}
static void keep(const Doc &d) { static Sink s; s.ls.push_back(d.ls[0]); } // expected-error {{every thread can reach the global 's', and 'Sink' is not safe to share [weavec-safe:thread-share]}}
static void caller6() { erased(keep); } // expected-error {{'keep' keeps its parameter 1, and nothing that calls it through 'std::function<void (const w127::Doc &)>' sees that [weavec-safe:escape]}}
static void caller7(Sink &s) { erased([&s](const Doc &d) { s.ls = d.ls; }); } // expected-error {{the lambda keeps its parameter 1, and nothing that calls it through 'std::function<void (const w127::Doc &)>' sees that [weavec-safe:escape]}}
static void caller8() { erased([](const Doc &d) { static Sink s; s.ls = d.ls; }); } // expected-error {{the lambda keeps its parameter 1, and nothing that calls it through 'std::function<void (const w127::Doc &)>' sees that [weavec-safe:escape]}} // expected-error {{every thread can reach the global 's', and 'Sink' is not safe to share [weavec-safe:thread-share]}}
static void caller9() { erased([](const Doc &d) { Sink s; s.ls = d.ls; }); }
} // namespace w127
