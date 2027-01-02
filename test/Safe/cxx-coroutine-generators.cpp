// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 §4, §5: a generator changes what it was given at each step, what it
// gave ends at the next, and a view that it gave points where its arguments do.
#include <weavec/generator.h>
#include <weavec/task.h>
#include <map>
#include <mutex>
#include <functional>
#include <span>
#include <string>
#include <string_view>
using weavec::generator;
using weavec::run;
using weavec::task;
struct Store { std::vector<std::string> names; std::string title; };
generator<int> upto(int n) { for (int i = 0; i < n; ++i) co_yield i; }
generator<std::string> lines(std::string text) {
  std::string line;
  for (char c : text) {
    if (c == '\n') { co_yield line; line.clear(); } else line += c;
  }
}
generator<std::string_view> words(std::string_view text) {
  while (!text.empty()) {
    const std::size_t end = text.find(' ');
    co_yield text.substr(0, end);
    if (end == std::string_view::npos) co_return;
    text.remove_prefix(end + 1);
  }
}
generator<std::string> names_of(const Store &s) {
  for (const std::string &n : s.names) co_yield n;
}
generator<std::string_view> views_of(const Store &s) {
  for (const std::string &n : s.names) co_yield n;
}
generator<std::string_view> local_view(std::string text) {
  std::string mine = text;
  co_yield mine; // expected-error {{what the coroutine yields points into 'mine', which its frame holds [weavec-safe:escape]}}
}
generator<std::string_view> param_view(std::string text) {
  co_yield std::string_view(text); // expected-error {{what the coroutine yields points into 'text', which its frame holds [weavec-safe:escape]}}
}
int sum() { int n = 0; for (int i : upto(4)) n += i; return n; }
std::vector<std::string_view> collect(std::string_view text) {
  std::vector<std::string_view> all;
  for (std::string_view w : words(text)) all.push_back(w);
  return all;
}
std::vector<std::string> collect_names(const Store &s) {
  std::vector<std::string> all;
  for (const std::string &n : names_of(s)) all.push_back(n);
  return all;
}
std::vector<std::string_view> collect_views(const Store &s) {
  std::vector<std::string_view> all;
  for (std::string_view n : views_of(s)) all.push_back(n);
  return all;
}
std::vector<std::string_view> collect_lines_bad() {
  std::vector<std::string_view> all;
  for (const std::string &n : lines("a b")) all.push_back(n);
  return all; // expected-error {{'all' points into 'lines("a b")', which 'operator++' may have changed [weavec-safe:stale-borrow]}} // expected-error {{what is returned points into 'lines("a b")', which does not outlive the function [weavec-safe:escape]}}
}
int change_bad(Store &s) {
  int n = 0;
  for (const std::string &each : names_of(s)) { // expected-error {{the loop over 'names_of(s)' continues after 'push_back' may have changed 's.names' [weavec-safe:stale-borrow]}}
    s.names.push_back("x");
    n += static_cast<int>(each.size()); // expected-error {{'each' points into 's.names', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  } // expected-error {{the loop over 'names_of(s)' continues after 'push_back' may have changed 's.names' [weavec-safe:stale-borrow]}}
  return n;
}
int change_other(Store &s) {
  int n = 0;
  for (std::string_view w : words(s.title)) {
    s.names.push_back(std::string(w));
    ++n;
  }
  return n;
}
int temp_ok() {
  int n = 0;
  auto g = words("a b c");
  for (std::string_view w : g) n += static_cast<int>(w.size());
  return n;
}
int temp_bad() {
  int n = 0;
  auto g = words(std::string("a b") + " c");
  for (std::string_view w : g) n += static_cast<int>(w.size()); // expected-error {{'g' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}} // expected-error {{'g' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return n;
}
int range_temp_bad() {
  int n = 0;
  for (std::string_view w : words(std::string("a b") + " c")) // expected-error {{'words(std::string("a b") + " c")' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
    n += static_cast<int>(w.size());
  return n;
}
int step_bad() {
  auto g = lines("a\nb\n");
  auto it = g.begin();
  const std::string &first = *it;
  ++it;
  return static_cast<int>(first.size()); // expected-error {{'first' points into 'g', which 'operator++' may have changed [weavec-safe:stale-borrow]}}
}
int step_ok() {
  auto g = lines("a\nb\n");
  auto it = g.begin();
  const std::string first = *it;
  ++it;
  return static_cast<int>(first.size() + (*it).size());
}
generator<int> tree(int depth) {
  if (depth == 0) co_return;
  for (int each : tree(depth - 1)) co_yield each;
  co_yield depth;
}
