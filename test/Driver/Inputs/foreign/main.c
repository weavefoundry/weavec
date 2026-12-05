#include <stdio.h>
#include "lib.h"
#ifdef CONTRACTS
#include "contracts.h"
#endif
int helper(int x);
int main(void) {
  char text[8];
  int values[3] = {1, 2, 3};
  printf("%d %d %d\n", lib_fill(text, 8), lib_sum(values, 3), helper(4));
  return 0;
}
