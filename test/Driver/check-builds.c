// RFC 0059 amendment 16: of several builds, `weavec check` takes one whose code
// is safe, and says so when it had nothing to check.
//
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: mkdir -p build/checked build/plain
// RUN: sed "s|DIR|%/t|g; s|FLAG|-fweavec-safe|" db.json > build/checked/compile_commands.json
// RUN: sed "s|DIR|%/t|g; s|FLAG|-fno-weavec|" db.json > build/plain/compile_commands.json
// RUN: touch -d 2001-01-01 build/checked/compile_commands.json || touch -t 200101010000 build/checked/compile_commands.json
// RUN: not %weavec check --no-cache | FileCheck %s
// RUN: not %weavec check --no-cache -p build/plain | FileCheck %s --check-prefix=PLAIN
// RUN: not %weavec check --no-cache --json -p build/plain

// CHECK: error: {{.*}}[weavec-safe:escape]
// PLAIN: weavec: nothing was checked: every compile of {{.*}}compile_commands.json says -fno-weavec (name another build with '-p <dir>')

//--- db.json
[
{"directory": "DIR", "file": "DIR/a.c", "command": "cc FLAG -c DIR/a.c -o a.o"}
]
//--- a.c
int *f(void);
int *f(void) {
  int x = 1;
  int *p = &x;
  return p;
}
