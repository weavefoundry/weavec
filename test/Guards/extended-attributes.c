// <sys/xattr.h> has rows (RFC 0057 §4.3): safe code calls it with no
// contract, and a size larger than the buffer stops, whatever the file has.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t | FileCheck %s
// RUN: %t.full | FileCheck %s
// RUN: not --crash %t get 2>&1 | FileCheck %s --check-prefix=GET
// RUN: not --crash %t.full get 2>&1 | FileCheck %s --check-prefix=GET
// RUN: not --crash %t list 2>&1 | FileCheck %s --check-prefix=LIST
// RUN: not --crash %t.full list 2>&1 | FileCheck %s --check-prefix=LIST
// RUN: not --crash %t set 2>&1 | FileCheck %s --check-prefix=SET
// RUN: not --crash %t.full set 2>&1 | FileCheck %s --check-prefix=SET
// CHECK: -1 -1 -1 -1
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <weavec.h>

#ifdef __APPLE__
#define GET(path, name, value, size) getxattr(path, name, value, size, 0, 0)
#define SET(path, name, value, size) setxattr(path, name, value, size, 0, 0)
#define LIST(path, names, size) listxattr(path, names, size, 0)
#else
#define GET(path, name, value, size) getxattr(path, name, value, size)
#define SET(path, name, value, size) setxattr(path, name, value, size, 0)
#define LIST(path, names, size) listxattr(path, names, size)
#endif

static const char file[] = "/no such/file";

__attribute__((noinline)) static ssize_t get(char *buffer, size_t n) {
  // GET: weavec: {{.*}} at {{.*}}extended-attributes.c:[[@LINE+1]]:{{[0-9]+}}: write of 17 bytes at
  return GET(file, "user.note", buffer, n);
}
__attribute__((noinline)) static ssize_t list(char *buffer, size_t n) {
  // LIST: weavec: {{.*}} at {{.*}}extended-attributes.c:[[@LINE+1]]:{{[0-9]+}}: write of 17 bytes at
  return LIST(file, buffer, n);
}
__attribute__((noinline)) static int set(const char *value, size_t n) {
  // SET: weavec: {{.*}} at {{.*}}extended-attributes.c:[[@LINE+1]]:{{[0-9]+}}: read of 17 bytes at
  return SET(file, "user.note", value, n);
}

int main(int argc, char **argv) {
  char buffer[16] = "";
  const char *what = argc > 1 ? argv[1] : "";
  if (strcmp(what, "get") == 0)
    get(buffer, sizeof buffer + 1);
  if (strcmp(what, "list") == 0)
    list(buffer, sizeof buffer + 1);
  if (strcmp(what, "set") == 0)
    set(buffer, sizeof buffer + 1);
  // A null buffer of no bytes asks for the size.
  printf("%zd %zd %zd %d\n", get(NULL, 0), get(buffer, sizeof buffer),
         list(buffer, sizeof buffer), set(buffer, 4));
}
