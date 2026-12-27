// RFC 0052 amendment 25: a function that keeps an address where the only borrows
// are plain pointers says so (WEAVEC_ESCAPES), and is checked for it, so one that
// says nothing keeps nothing of what it is lent. One that may keep a view of it
// is read from the types.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

struct Parser {
  std::vector<void *> data;
  const char *at = nullptr;
  int lines = 0;
};
int command(const char *text, Parser &parser);
int keep(const char *WEAVEC_ESCAPES text, Parser &parser);
int read(const std::string &text, Parser &parser);

void loop(Parser &parser, std::vector<std::string> input) {
  while (!input.empty()) {
    std::string line = input.back();
    input.pop_back();
    if (command(line.c_str(), parser) != 0 || read(line, parser) != 0)
      return;
    ++parser.lines;
  }
}
void kept(Parser &parser) {
  std::string line = "a";
  keep(line.c_str(), parser); // expected-error {{a borrow of 'line' is stored in what 'keep' keeps, which outlives it [weavec-safe:escape]}} expected-error {{a borrow of 'line' is stored in 'parser', which outlives it [weavec-safe:escape]}}
}
int broken(const char *text, Parser &parser) {
  parser.at = text; // expected-error {{the address of 'text' is kept by 'parser.at', and 'broken' only borrows it [weavec-safe:escape]}}
  return 0;
}

struct Views {
  std::vector<std::string_view> all;
};
int split(const char *text, Views &views);
void views(Views &views) {
  std::string line = "a b";
  split(line.c_str(), views); // expected-error {{a borrow of 'line' is stored in 'views', which outlives it [weavec-safe:escape]}}
}

// Amendment 123: what a local owns through a std::unique_ptr, or in a container,
// ends with it.
struct Variables {
  std::vector<double *> all;
  void add(double *WEAVEC_ESCAPES p) { all.push_back(p); }
  double first() const { return *all[0]; }
};
double boxed() {
  double x = 1;
  auto p = std::make_unique<Variables>();
  p->add(&x);
  (*p).add(&x);
  std::vector<Variables> several(2);
  several[0].add(&x);
  return p->first();
}
std::unique_ptr<Variables> returned() {
  double x = 1;
  auto p = std::make_unique<Variables>();
  p->add(&x);
  return p; // expected-error {{'p' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
}
double outlived() {
  auto p = std::make_unique<Variables>();
  {
    double x = 1;
    p->add(&x);
  }
  return p->first(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
double elsewhere(Variables *WEAVEC_ESCAPES a) {
  std::vector<Variables *> pointers{a};
  double x = 1;
  pointers[0]->add(&x); // expected-error {{a borrow of 'x' is stored in what 'add' keeps, which outlives it [weavec-safe:escape]}}
  return 1;
}
