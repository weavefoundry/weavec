// RFC 0059 §6, amendment 15: a target of the build is checked against the
// libraries that define the functions it uses, as its link would be. A library
// that it uses nothing of may have a struct of the same name.
//
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: sed "s|DIR|%/t|g" db.json > compile_commands.json
// RUN: not %weavec check --no-cache | FileCheck %s --implicit-check-not=error:

// CHECK: error: 'drop' is declared differently in two safe units [weavec-safe:definition-mismatch]
// CHECK-NOT: options
// CHECK: weavec: 1 error from 1 cause

//--- db.json
[
{"directory": "DIR", "file": "DIR/main.c", "output": "CMakeFiles/app.dir/main.c.o",
 "command": "cc -fweavec-safe -c DIR/main.c -o CMakeFiles/app.dir/main.c.o"},
{"directory": "DIR", "file": "DIR/lib.c", "output": "CMakeFiles/core.dir/lib.c.o",
 "command": "cc -fweavec-safe -c DIR/lib.c -o CMakeFiles/core.dir/lib.c.o"},
{"directory": "DIR", "file": "DIR/other.c", "output": "CMakeFiles/other.dir/other.c.o",
 "command": "cc -fweavec-safe -c DIR/other.c -o CMakeFiles/other.dir/other.c.o"}
]
//--- lib.c
#include <stdlib.h>
#include <weavec.h>
struct options {
  int level;
};
int level(const struct options *options);
int level(const struct options *options) { return options->level; }
void drop(char *WEAVEC_OWNED text);
void drop(char *text) { free(text); }
// (The same bound, whatever the parameter is called.)
int total(const int *WEAVEC_COUNTED_BY(count) values, size_t count);
int total(const int *values, size_t count) {
  int sum = 0;
  for (size_t i = 0; i < count; i++)
    sum += values[i];
  return sum;
}
//--- other.c
struct options {
  long size;
  char name[8];
};
long size(const struct options *options);
long size(const struct options *options) { return options->size; }
//--- main.c
#include <stddef.h>
#include <weavec.h>
struct options {
  int level;
};
int level(const struct options *options);
void drop(char *text);
int total(const int *WEAVEC_COUNTED_BY(n) p, size_t n);
int main(void) {
  struct options options = {.level = 1};
  int values[2] = {1, 2};
  char text[2] = "x";
  drop(text);
  return level(&options) + total(values, 2);
}
