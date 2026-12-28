// RFC 0056 amendment 69: what ends an answer that a function keeps. A local
// array ends one where its lifetime ends, on that path alone; the runtime's own
// checks end none; and a block whose type changed is asked about again.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t
// RUN: %t && env WEAVEC_RT_STATS=1 %t 2>&1 | FileCheck %s --check-prefix=COUNT
// RUN: not --crash %t shared 2>&1 | FileCheck %s --check-prefix=SHARED
// RUN: not --crash %t tail 2>&1 | FileCheck %s --check-prefix=TAIL
// RUN: not --crash %t before 2>&1 | FileCheck %s --check-prefix=BEFORE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct object {
  int kind;
};
struct number {
  struct object object;
  long value;
};
struct vm {
  long *WEAVEC_OWNED stack;
  int size;
  const unsigned char *ip;
  struct object *WEAVEC_OWNED constant;
  int texts;
};

// The table's text is a local array of a path that does not run; the
// conversion is the runtime's check.
__attribute__((noinline)) static void show(struct vm *vm, const char *text) {
  vm->texts += (int)strlen(text);
}

__attribute__((noinline)) static long run(struct vm *vm) {
  int top = 0;
  for (;;) {
    // COUNT-DAG: weavec: runtime: 1 bounds found at {{.*}}found-bounds-interpreter.c:[[#@LINE+1]]:{{.*}} (run, 'vm->ip')
    switch (*vm->ip++) {
    case 0:
      return vm->stack[0];
    case 1:
      // COUNT-DAG: weavec: runtime: 1 bounds found at {{.*}}found-bounds-interpreter.c:[[#@LINE+1]]:{{.*}} (run, 'vm->stack')
      vm->stack[top++] = ((struct number *)vm->constant)->value;
      break;
    case 2:
      top--;
      vm->stack[top - 1] += vm->stack[top];
      break;
    case 3: {
      char text[32];
      snprintf(text, sizeof text, "%ld", vm->stack[top - 1]);
      show(vm, text);
      break;
    }
    }
  }
}

// Arrays of two blocks may have one place: the second is shorter.
struct cursor {
  const long *at;
};
__attribute__((noinline)) static void fill(long *WEAVEC_COUNTED_BY(n) p, int n) {
  for (int i = 0; i < n; i++)
    p[i] = i;
}
__attribute__((noinline)) static long shared(int turns, int index) {
  long sum = 0;
  for (int i = 0; i < turns; i++) {
    struct cursor c;
    if (i % 2 == 0) {
      long first[16];
      fill(first, 16);
      c.at = first;
      sum += c.at[index];
    } else {
      long second[4];
      fill(second, 4);
      c.at = second;
      // SHARED: weavec: {{(pointer-)?}}out-of-bounds at {{.*}}found-bounds-interpreter.c:[[#@LINE+1]]:
      sum += c.at[index];
    }
  }
  return sum;
}

// The elements after a header: one answer for each block, whatever its size.
struct text {
  struct text *next;
  int length;
  char bytes[];
};
static struct text *WEAVEC_OWNED make(const char *WEAVEC_NULL_TERMINATED from) {
  const size_t length = strlen(from);
  struct text *text = calloc(1, sizeof *text + length + 1);
  if (text == NULL)
    exit(1);
  text->length = (int)length;
  memcpy(text->bytes, from, length + 1);
  return text;
}
__attribute__((noinline)) static int at(const char *p, int i) {
  // TAIL: weavec: pointer-out-of-bounds at {{.*}}found-bounds-interpreter.c:[[#@LINE+2]]:
  // BEFORE: weavec: pointer-out-of-bounds at {{.*}}found-bounds-interpreter.c:[[#@LINE+1]]:
  return p[i];
}

int main(int argc, char **argv) {
  const char *mode = argc > 1 ? argv[1] : "";
  static const unsigned char code[] = {1, 1, 2, 1, 2, 1, 2, 1, 2, 0};
  struct number *one = calloc(1, sizeof *one);
  if (one == NULL)
    return 1;
  one->value = 1;
  struct vm vm = {.stack = calloc(8, sizeof(long)), .size = 8, .ip = code};
  if (vm.stack == NULL)
    exit(1);
  vm.constant = &one->object;
  const long result = run(&vm);
  free(vm.stack);
  free(vm.constant);

  long sum = shared(4, 3);
  if (strcmp(mode, "shared") == 0)
    sum = shared(4, 4);

  struct text *small = make("abc");
  struct text *large = make("a longer text than that");
  int found = 0;
  for (int i = 0; i < 4; i++) {
    const struct text *const each = i % 2 == 0 ? small : large;
    found += at(each->bytes, i) + at(each->bytes + 1, i - 1);
  }
  if (strcmp(mode, "tail") == 0)
    found += at(small->bytes + 1, (int)strlen("a longer text than that"));
  if (strcmp(mode, "before") == 0)
    found += at(small->bytes + 1, -2);
  free(small);
  free(large);
  printf("%ld %ld %d\n", result, sum, found);
  return result == 5 && sum == 12 ? 0 : 1;
}
