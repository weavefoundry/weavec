#include <weavec.h>
WEAVEC_FOREIGN int lib_fill(char *WEAVEC_COUNTED_BY(n) out, int n);
WEAVEC_FOREIGN int lib_sum(const int *WEAVEC_COUNTED_BY(count) values, int count);
