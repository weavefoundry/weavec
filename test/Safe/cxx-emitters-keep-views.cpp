// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 148: a lambda in a member of an object is run by the calls
// of the object's functions, and what it stores of what it is given ends there.
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

void use(std::string_view);

struct Emitter {
  std::function<void(std::string_view)> on;
  void emit() {
    std::string text = "x";
    on(text);
  }
};
struct Elsewhere {
  std::function<void(std::string_view)> on;
  void emit();
};
template <class F> struct Holder {
  F on;
  void emit() {
    std::string text = "x";
    on(text);
  }
};

void made() {
  std::string_view last;
  Emitter emitter{[&](std::string_view text) { last = text; }};
  emitter.emit(); // expected-error {{the lambda keeps what 'emit' gives it in 'last', and 'emit' may end it before it returns [weavec-safe:escape]}}
  use(last);
}
void otherFile() {
  std::string_view last;
  Elsewhere emitter{[&](std::string_view text) { last = text; }};
  emitter.emit(); // expected-error {{the lambda keeps what 'emit' gives it in 'last', and 'emit' may end it before it returns [weavec-safe:escape]}}
  use(last);
}
void set() {
  std::string_view last;
  Elsewhere emitter;
  emitter.on = [&](std::string_view text) { last = text; };
  emitter.emit(); // expected-error {{the lambda keeps what 'emit' gives it in 'last', and 'emit' may end it before it returns [weavec-safe:escape]}}
  use(last);
}
void inTemplate() {
  std::string_view last;
  Holder holder{[&](std::string_view text) { last = text; }};
  holder.emit(); // expected-error {{the lambda keeps what 'emit' gives it in 'last', and 'emit' may end it before it returns [weavec-safe:escape]}}
  use(last);
}
void byPointer() {
  std::string_view last;
  auto emitter = std::make_unique<Elsewhere>(
      Elsewhere{[&](std::string_view text) { last = text; }}); // expected-error {{the lambda is kept by 'on' and captures 'last' by reference [weavec-safe:escape]}}
  emitter->emit();
  use(last);
}

// A lambda that copies what it is given keeps nothing.
void copies() {
  std::vector<std::string> all;
  Emitter emitter{[&](std::string_view text) { all.emplace_back(text); }};
  emitter.emit();
  use(all[0]);
}
