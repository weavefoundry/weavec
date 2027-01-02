// RFC 0049 amendment 28: what one run of the fixer withdrew, the next one tries
// again if it may write more, or if the program has changed.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && echo '[{"directory":".","file":"f.c","command":"weavec-cc -fweavec-safe -c f.c"}]' > compile_commands.json
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix --level=certain | FileCheck %s --check-prefix=CERTAIN
// RUN: FileCheck %s --check-prefix=LEFT --input-file=%t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix --level=certain | FileCheck %s --check-prefix=SAME
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix | FileCheck %s --check-prefix=LIKELY
// RUN: FileCheck %s --input-file=%t/f.c
// RUN: cd %t && %weavec check
// CERTAIN: round 1: 1 edit in 1 file (1 certain, 0 likely)
// SAME: round 1: nothing to apply
// LIKELY: 0 after
#include <stdlib.h>
#include <weavec.h>

struct env {
  struct env *parent;
};
struct closure {
  struct env *env;
};

static void init(struct closure *c, struct env *WEAVEC_ESCAPES env) {
  c->env = env;
}
// LEFT: static void make(struct closure *c, struct env *env) {
// CHECK: static void make(struct closure *c, struct env *WEAVEC_ESCAPES env) {
static void make(struct closure *c, struct env *env) { init(c, env); }

int one(const struct closure *c, struct env *env) {
  struct closure mine = {0};
  make(&mine, env);
  return c->env == mine.env;
}
int two(const struct closure *c, struct env *env) {
  struct closure mine = {0};
  make(&mine, env);
  return c->env == mine.env;
}
