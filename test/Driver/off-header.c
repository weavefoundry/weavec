// A file with annotations compiles as plain Clang too: `-fno-weavec` finds
// <weavec.h>.
// RUN: %weavec_cc -fno-weavec -fsyntax-only -Werror %s
#include <weavec.h>
#ifdef __WEAVEC__
#error "-fno-weavec is plain Clang"
#endif
void give(char *WEAVEC_OWNED text);
