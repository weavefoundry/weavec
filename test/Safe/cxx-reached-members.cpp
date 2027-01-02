// RFC 0047 §5.2 (W): which object a change through a kept pointer reaches: what
// a local reference was taken from, and what a reference member names, which is
// no part of the object that holds the reference.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <string>
#include <vector>
struct Room {
  std::vector<std::string> items;
};
struct WEAVEC_ALIASED Shared {
  std::vector<std::string> items;
};
struct WEAVEC_ALIASED Holder {
  Room &room;
  Shared &shared;
  std::vector<int> own;
};
struct Game {
  Shared *shared = nullptr;
  Room *room = nullptr;
  Holder *holder = nullptr;
  void aliased() {
    auto &items = shared->items;
    items.clear();
    Shared &all = *shared;
    all.items.clear();
    holder->own.clear();
    holder->shared.items.clear();
  }
  void bad() {
    auto &items = room->items;
    items.clear(); // expected-error {{'items' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
    Room &all = *room;
    all.items.clear(); // expected-error {{'all.items' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
  }
  void member() { holder->room.items.clear(); } // expected-error {{'this->holder->room.items' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
};
