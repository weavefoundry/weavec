// RFC 0059 §6, §7: when `weavec check` has every unit of the database it
// says what the link would (two units that disagree about a type they share, a
// call to a function no unit defines and nothing describes), and with
// --deny-exempt what is not held to the rules. --as-built checks the units as
// the build compiles them, and the summary says which those rules would miss.
//
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: sed "s|DIR|%/t|g" db.json > compile_commands.json
// RUN: not %weavec check --no-cache | FileCheck %s
// RUN: not %weavec check --no-cache --format=json | FileCheck %s --check-prefix=JSON
// RUN: %weavec check --no-cache a.c | FileCheck %s --check-prefix=PART
// RUN: %weavec check --no-cache --deny-exempt b.c | FileCheck %s --check-prefix=PART
// RUN: not %weavec check --no-cache --deny-exempt a.c | FileCheck %s --check-prefix=EXEMPT
// RUN: %weavec check --no-cache --allow-exempt=a.c --allow-exempt=foreign.h a.c | FileCheck %s --check-prefix=PART
// RUN: not %weavec check --no-cache --allow-exempt=b.c a.c | FileCheck %s --check-prefix=EXEMPT
// RUN: %weavec check --no-cache --as-built old.c | FileCheck %s --check-prefix=BUILT
// RUN: not %weavec check --no-cache old.c | FileCheck %s --check-prefix=OLD

// CHECK: a.c:3:8: error: 'struct pair' is defined differently in two safe units [weavec-safe:definition-mismatch]
// CHECK: b.c:2:8: note: here it is 16 bytes: 'int first', 'long second' (b.c)
// CHECK: a.c:14:3: error: 'elsewhere' is called by safe code and no code WeaveC compiled defines it [weavec-safe:foreign-call]
// CHECK-NOT: called here
// CHECK: note: say what it does with what it is given: 'WEAVEC_FOREIGN int elsewhere(int *value);'
// CHECK: old.c:4:3: error: {{.*}}[weavec-safe:owner-leak]
// CHECK: weavec: 3 errors from 3 causes
// CHECK: weavec: 2 declarations are exempt from the rules (--deny-exempt lists them)
// CHECK-NEXT: weavec: the build does not compile 1 of 3 files as safe: add -fweavec-safe to its flags, or WEAVEC_SAFE_FILE to the file

// JSON: "rule":"definition-mismatch"
// JSON: "function":"main"{{.*}}"rule":"foreign-call"
// JSON: "exempt":2,

// PART: weavec: no errors (1 compile checked;
// EXEMPT-DAG: a.c:8: error: 'read_register' is exempt from the rules (WEAVEC_GUARDED) [weavec-safe:exempt]
// EXEMPT-DAG: foreign.h:2:20: error: the contract of 'known' is not checked (WEAVEC_FOREIGN) [weavec-safe:exempt]
// BUILT: weavec: no errors
// OLD: old.c:4:3: error:

//--- db.json
[
  {"directory": "DIR", "file": "a.c", "arguments": ["weavec-cc", "-fweavec-safe", "-c", "a.c", "-o", "a.o"]},
  {"directory": "DIR", "file": "b.c", "arguments": ["weavec-cc", "-fweavec-safe", "-c", "b.c", "-o", "b.o"]},
  {"directory": "DIR", "file": "old.c", "arguments": ["cc", "-c", "old.c", "-o", "old.o"]}
]
//--- foreign.h
#include <weavec.h>
WEAVEC_FOREIGN int known(int *value);
//--- a.c
#include "foreign.h"
#include <stdint.h>
struct pair {
  int first;
  int second;
};
int swap(struct pair *p);
WEAVEC_GUARDED int read_register(uintptr_t a) {
  return *(volatile int *)a;
}
int elsewhere(int *value);
int main(void) {
  struct pair p = {1, 2};
  elsewhere(&p.first);
  known(&p.second);
  return swap(&p) + read_register(0);
}
//--- b.c
#include <weavec.h>
struct pair {
  int first;
  long second;
};
int swap(struct pair *p) {
  int first = p->first;
  p->first = (int)p->second;
  p->second = first;
  return 0;
}
//--- old.c
#include <stdlib.h>
int old(void) {
  char *p = malloc(4);
  return p ? 1 : 0;
}
