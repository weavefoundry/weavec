// RFC 0054, amendment 38: a union of the program's with no tag, in C++: the
// members that hold no pointer are used, the others only assigned; bytes are
// not written into it, since a struct may have a tag for its type.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <cstring>
#include <string>
#include <string_view>
#include <weavec.h>

struct Object {
  int value;
};
union Word {
  long number;
  double real;
  const Object *object;
};
long number(Word word) { return word.number; }
Word made(double real) {
  Word word{};
  word.real = real;
  return word;
}
Word of(const Object &WEAVEC_ESCAPES object) {
  Word word{};
  word.object = &object;
  return word;
}
int value(Word word) {
  return word.object->value; // expected-error {{reading union member 'object' may reinterpret another member's bytes as a pointer}}
}
const Object *&reference(Word &word) {
  return word.object; // expected-error {{reading union member 'object' may reinterpret another member's bytes as a pointer}}
}
void bytes(Word &word, const char *WEAVEC_COUNTED_BY(8) from) {
  std::memcpy(&word, from, 8); // expected-error {{bytes are written into a 'Word', which holds a pointer ('object') they would forge}}
}

// The value of the assignment is what was stored, and no reference to it.
int stored(Word word, const Object &WEAVEC_ESCAPES object) {
  return (word.object = &object)->value;
}
int stored_reference(Word word, const Object &WEAVEC_ESCAPES object) {
  const Object *&at = (word.object = &object); // expected-error {{reading union member 'object' may reinterpret another member's bytes as a pointer}}
  word.number = 77;
  return at->value;
}
int through_member(Word word) {
  const auto member = &Word::object; // expected-error {{a pointer to the union member 'object' would read another member's bytes as a pointer}}
  return (word.*member)->value;
}

union Text {
  int number;
  std::string_view view;
};
void store(Text &text, std::string_view WEAVEC_ESCAPES view) {
  text.view = view;
}
int number(Text text) { return text.number; }
std::string_view view(Text text WEAVEC_LIFETIMEBOUND) {
  return text.view; // expected-error {{reading union member 'view' may reinterpret another member's bytes as a pointer}}
}

struct Named {
  Object *object;
  int id;
};
union Nested {
  int number;
  Named named;
};
int id(const Nested &nested) {
  return nested.named.id; // expected-error {{reading union member 'named' may reinterpret another member's bytes as a pointer}}
}

// With a destructor: not at all.
union Owner {
  Owner() : number(0) {}
  ~Owner() {}
  int number;
  std::string text;
};
int number(const Owner &owner) {
  return owner.number; // expected-error {{union member 'number' shares its bytes with 'text', which holds a pointer or an owner}}
}

// A union that is not given a tag is not copied into one that has it.
union Tagged {
  long number;
  const Object *object WEAVEC_WHEN(1);
};
struct Value {
  int kind;
  Tagged as WEAVEC_TAGGED_BY(kind);
};
void forge(Value &value) {
  Tagged word;
  word.number = 77;
  value.kind = 1;
  value.as = word; // expected-error {{'as' is used without 'kind'}}
}
