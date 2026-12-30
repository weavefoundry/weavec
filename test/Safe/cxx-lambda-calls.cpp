// RFC 0052 §5.1 (amendment): a call of a lambda ends the borrows into what it
// changes, not the captures it changes it through; a write of a number ends
// none; and a view it stores in a capture holds what it is a view of.
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <weavec.h>

struct Engine {
  virtual ~Engine() = default;
  virtual void print(const char *text) = 0;
};
struct Echo final : Engine {
  explicit Echo(std::ostream &out) : out_(out) {}
  void print(const char *text) override { out_ << text; }
  std::ostream &out_;
};
std::unique_ptr<Engine> makeEngine(std::ostream &out WEAVEC_LIFETIMEBOUND) {
  return std::make_unique<Echo>(out);
}
std::string twice() {
  std::ostringstream out;
  auto engine = makeEngine(out);
  const auto run = [&](const char *text) { engine->print(text); };
  run("a");
  run("b");
  const auto both = [&] {
    run("a");
    run("b");
  };
  both();
  both();
  engine->print("c");
  return out.str();
}

struct Frame {
  std::vector<std::string> names{"a"};
  std::shared_ptr<const Frame> outer;
  std::size_t next = 0;
};
std::size_t number(std::vector<Frame> &frames) {
  Frame &frame = frames.back();
  const auto step = [&] { frame.next += 2; };
  const std::string &text = frame.names[0];
  step();
  return text.size();
}
std::size_t ownResult(std::vector<Frame> &frames) {
  Frame &frame = frames.back();
  const Frame &outer = *frame.outer;
  const auto at = [&] { return frame.next++; };
  const auto name = [&]() -> const std::string & { return outer.names[at()]; };
  const std::string &text = name();
  return text.size();
}
std::size_t collected(const std::vector<std::string> &all) {
  std::vector<std::string_view> views;
  const auto keep = [&](std::string_view text) {
    if (!text.empty())
      views.push_back(text);
  };
  for (const auto &each : all)
    keep(each);
  keep(all.front());
  const std::string *found = nullptr;
  std::ranges::for_each(all, [&](const std::string &each) {
    if (each == "a")
      found = &each;
  });
  return views.size() + (found != nullptr ? found->size() : 0);
}

// The neighbors.
std::size_t owner(std::vector<Frame> &frames) {
  Frame &frame = frames.back();
  const auto drop = [&] { frame.names.clear(); };
  const std::string &text = frame.names[0];
  drop();
  return text.size(); // expected-error {{'text' was taken from 'frames' before the call of 'drop', which changes 'frames' [weavec-safe:stale-borrow]}}
}
int inner(std::vector<int> values) {
  const int &first = values[0];
  const auto grow = [&] { values.push_back(1); };
  const auto both = [&] { grow(); };
  both();
  return first; // expected-error {{'first' was taken from 'values' before the call of 'both', which changes 'values' [weavec-safe:stale-borrow]}}
}
int captured(std::vector<int> values) {
  std::span<int> view(values);
  const auto next = [&] {
    values.push_back(1);
    return view.size(); // expected-error {{'view' points into 'values', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  };
  next();
  return next(); // expected-error {{'next' was taken from 'values' before the call of 'next', which changes 'values' [weavec-safe:stale-borrow]}}
}
std::size_t assigned(std::vector<std::string> all) {
  std::string_view last = "a";
  const auto pick = [&] { last = all[0]; };
  pick();
  all.clear();
  return last.size(); // expected-error {{'last' points into 'all', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t pointer(std::vector<std::string> all) {
  const std::string *last = nullptr;
  [&] { last = &all[0]; }();
  all.clear();
  return last->size(); // expected-error {{'last' points into 'all', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t given() {
  std::vector<std::string_view> views;
  const auto keep = [&](std::string_view text) { views.push_back(text); };
  {
    std::string text = "a";
    keep(text);
  }
  return views.size(); // expected-error {{'views' points into 'text', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
// A function of the program the lambda is passed to may give it its own local.
void lines(const std::function<void(std::string_view)> &visit) {
  std::string line = "a";
  visit(line);
}
std::size_t visited() {
  std::string_view last;
  std::vector<std::string> copies;
  lines([&](std::string_view line) { copies.emplace_back(line); });
  lines([&](std::string_view line) { last = line; }); // expected-error {{the lambda keeps what 'lines' gives it in 'last', and 'lines' may end it before it returns [weavec-safe:escape]}}
  return last.size() + copies.size();
}
std::size_t held(std::vector<std::string> all) {
  std::string_view last;
  const std::function<void()> pick = [&] { last = all[0]; };
  pick();
  all.clear();
  return last.size(); // expected-error {{'last' points into 'all', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t threaded(std::vector<std::string> all) {
  std::string_view last;
  { std::jthread worker([&] { last = all[0]; }); }
  all.clear();
  return last.size(); // expected-error {{'last' points into 'all', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
template <class F> void each(F f) { f(0); }
std::size_t passed(std::vector<std::string> all) {
  std::optional<std::string_view> last;
  each([&](int i) {
    const std::string &name = all[i];
    last.emplace(name);
  });
  all.clear();
  return last->size(); // expected-error {{'last' points into 'all', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
