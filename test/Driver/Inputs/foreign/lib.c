#include "lib.h"
int lib_fill(char *out, int n) { for (int i = 0; i < n; ++i) out[i] = 'x'; return n; }
int lib_sum(const int *values, int count) { int s = 0; for (int i = 0; i < count; ++i) s += values[i]; return s; }
