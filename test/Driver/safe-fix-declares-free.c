// RFC 0061 amendment 48: a fix that writes `free` in a file that has no
// declaration of it includes <stdlib.h>.
// RUN: rm -rf %t && mkdir -p %t && grep -v RUN %s > %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c --check-prefix=WRITTEN
// FIX: 1 error before, 0 after
// WRITTEN: {{^}}#include <stdlib.h>
// WRITTEN: {{^}}  free(copy);
#include <string.h>
#include <weavec.h>
size_t twice(const char *WEAVEC_NULL_TERMINATED text) {
  char *copy = strdup(text);
  if (!copy)
    return 0;
  size_t n = strlen(copy);
  return 2 * n;
}
