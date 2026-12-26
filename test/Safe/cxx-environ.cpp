// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0053, amendment 107: a global of the C library that a program declares
// itself, as its manual page says to, is what the library's row says, whether
// or not a header declares it too. One of the program is its own.

#include <cstdio>
#include <cstdlib>

extern char **environ;
extern "C" char **arguments;

bool first() { return environ != nullptr && environ[0] != nullptr; }
bool second() { return arguments != nullptr; } // expected-error {{every thread can reach the global 'arguments', and 'char **' is not safe to share [weavec-safe:thread-share]}}
