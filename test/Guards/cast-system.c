// RFC 0054 amendment 42: a socket address is one of several structs of the
// system's headers that begin alike, whichever of them the program made; a
// 'void *' may carry it from one to another. The program's own structs are told
// apart as before.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t
// RUN: %t
// RUN: not --crash %t x 2>&1 | FileCheck %s
#include <netinet/in.h>
#include <stdio.h>
#include <sys/socket.h>
#include <weavec.h>

struct mine {
  int a;
  int b;
};
struct other {
  float a;
  float b;
};

static void *any(void *p WEAVEC_LIFETIMEBOUND) { return p; }

int main(int argc, char **argv) {
  (void)argv;
  struct sockaddr_storage storage = {0};
  struct sockaddr *address = any(&storage);
  address->sa_family = AF_INET;
  struct sockaddr_in in = {0};
  in.sin_family = AF_INET;
  const struct sockaddr *second = any(&in);
  if (address->sa_family != second->sa_family)
    return 1;
  if (argc > 1) {
    struct mine own = {1, 2};
    // CHECK: weavec: bad-cast at {{.*}}cast-system.c:[[@LINE+1]]
    const struct other *wrong = any(&own);
    printf("%f\n", (double)wrong->a);
  }
  return 0;
}
