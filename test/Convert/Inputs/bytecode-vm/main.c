#include "vm.h"
#include <stdio.h>

int main(void) {
  static const char *const programs[] = {
      "print 1 + 2 * 3; print (1 + 2) * 3 == 9; print !nil;",
      "var a = \"he\"; var b = \"llo\"; print a + b; print a + b == \"hello\";",
      "var i = 0; var s = \"\"; while (i < 5) { s = s + \"x\"; i = i + 1; print s; }",
      "if (1 > 2) print \"no\"; else print \"yes\";",
      "print undefined;",
      "x = 1;",
      "print 1 + ; print \"open",
      "print -\"a\";",
      "var n = 0; var sum = 0; while (n < 1000) { sum = sum + n; n = n + 1; } print sum;",
  };
  VM vm;
  vm_init(&vm);
  for (size_t i = 0; i < sizeof programs / sizeof programs[0]; i++)
    printf("=> %d\n", interpret(&vm, programs[i]));
  vm_free(&vm);
  return 0;
}
