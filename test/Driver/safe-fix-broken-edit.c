// RFC 0049 amendment 30: an edit that a compile rejects is taken out alone, if
// the compiler says that it is on that line; the others of its round stay.
// RUN: rm -rf %t && split-file %s %t
// RUN: sed "s|DIR|%t|g" %t/commands.in > %t/compile_commands.json
// RUN: cd %t && %weavec fix > %t/out 2>&1 || true
// RUN: FileCheck %s --check-prefix=FIX < %t/out
// RUN: FileCheck %s --check-prefix=AFTER < %t/a.c
// FIX: fix: round 1: took out 1 edit that broke a compile: {{.*}}a.c:
// FIX: 1 withdrawn
// AFTER: const char *WEAVEC_ESCAPES name
// AFTER-NOT: free

//--- commands.in
[{"directory": "DIR", "file": "a.c", "command": "cc -c a.c -o a.o"},
 {"directory": "DIR", "file": "a.c", "command": "cc -DOTHER -c a.c -o b.o"}]
//--- a.c
#include <stdlib.h>
struct s {
  const char *name;
};
void set(struct s *s, const char *name) { s->name = name; }
char *make(void) {
  char *t = malloc(3);
#ifdef OTHER
#define t 5
#endif
  return NULL;
}
