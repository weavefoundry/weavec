// RFC 0054 amendment 23, in C++: `static_cast` from `void *` to a pointer to
// `const` pointers is checked when it runs; one that could write them is an
// error, as is `qsort` over parts of objects that hold pointers.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note,remark %s
#include <cstdlib>
#include <cstring>

struct Entry { const char *name; long order; };

static int byString(const void *a, const void *b) {
  return std::strcmp(*static_cast<const char *const *>(a),
                     *static_cast<const char *const *>(b));
}
void sort(Entry (&entries)[4], const char *(&names)[4]) {
  std::qsort(names, 4, sizeof names[0], byString);
  std::qsort(entries, 4, sizeof(Entry), byString);
  std::qsort(entries, 8, sizeof(char *), byString); // expected-error {{[weavec-safe:pointer-bytes]}}
}
void store(void *place) {
  *static_cast<const char **>(place) = "x"; // expected-error {{[weavec-safe:pointer-cast]}}
}
