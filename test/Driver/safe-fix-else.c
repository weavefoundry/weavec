// RFC 0061 amendment 10: a block that one branch gives up is released in the
// other.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// FIX: errors before, 2 after
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
WEAVEC_SAFE_FILE

struct value {
  int type;
  char *WEAVEC_OWNED key;
  char *WEAVEC_OWNED other;
};

// CHECK-LABEL: int one_line(
int one_line(struct value *v, char *WEAVEC_OWNED key) {
  // CHECK: v->key = key; } else { free(key); }{{$}}
  if (v->type == 1) { free(v->key); v->key = key; }
  v->type++;
  return 0;
}
// CHECK-LABEL: int two_lines(
int two_lines(struct value *v, char *WEAVEC_OWNED key) {
  free(v->key);
  v->key = NULL;
  // CHECK: {{^}}  else{{$}}
  // CHECK-NEXT: {{^}}    free(key);{{$}}
  if (v->type == 1)
    v->key = key;
  return 0;
}
// CHECK-LABEL: void block(
void block(struct value *v, const char *text) {
  char *copy = strdup(text);
  if (!copy)
    return;
  // CHECK: {{^}}  } else {{[{]$}}
  // CHECK-NEXT: {{^}}    free(copy);{{$}}
  // CHECK-NEXT: {{^}}  }{{$}}
  if (v->type == 1) {
    free(v->key);
    v->key = copy;
  }
}
// Another branch may have it: no release fits.
// CHECK-LABEL: int two_owners(
int two_owners(struct value *v, char *WEAVEC_OWNED key) {
  free(v->key);
  v->key = NULL;
  if (v->type == 1)
    v->key = key;
  if (v->type == 2) {
    free(v->other);
    v->other = key;
  }
  // CHECK-NOT: {{^}}  {{(} )?}}else
  return 0;
}
