// RFC 0041 amendment 36: a safe C++ function that keeps what it is given
// (WEAVEC_ESCAPES after a reference's `&`) may be given a local by code that is
// not safe, of WeaveC or of another compiler: it is trusted to keep the local for
// as long as it is used. A safe caller's local is placed in typed memory.
// RUN: %weavec_cxx -std=c++20 -O1 -fweavec-safe -c %s -o %t.o
// RUN: %weavec_cxx -std=c++20 -O1 -c %S/Inputs/kept-from-guarded-caller.cpp -o %t.caller.o
// RUN: %weavec_cxx %t.o %t.caller.o -o %t
// RUN: %t safe
// RUN: %t
#include <cstring>
#include <vector>
#include <weavec.h>

struct Counter {
  long hits = 0;
};
struct Registry {
  std::vector<Counter *> counters;
};
[[gnu::noinline]] void enroll(Registry &r, Counter &WEAVEC_ESCAPES c) {
  r.counters.push_back(&c);
}

[[gnu::noinline]] long fromSafe() {
  Registry r;
  Counter mine;
  enroll(r, mine);
  return mine.hits;
}

long fromGuarded();
int main(int argc, char **argv) {
  if (argc > 1)
    return static_cast<int>(fromSafe());
  return static_cast<int>(fromGuarded());
}
