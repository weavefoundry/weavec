// RFC 0058: a block a pointer was stored to as a reference is not reused
// while the pointer exists. A request keeps a pointer to its session, the
// session is closed and another opened for another user: in the fast build
// the stale reference reads its own dead session, zeroed, and the new
// session is untouched; the checked build stops at the read.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: %t.fast | FileCheck %s --check-prefix=FAST
// RUN: %weavec_cc -O2 -g -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: not --crash %t.full 2>&1 | FileCheck %s --check-prefix=FULL
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct session {
  long balance;
  long admin;
};

struct server {
  struct session *WEAVEC_OWNED slot;
  struct session *pending; // a reference
  long amount;
};

static void open_session(struct server *s, long admin, long balance) {
  struct session *made = calloc(1, sizeof(struct session));
  if (made == NULL)
    exit(1);
  made->admin = admin;
  made->balance = balance;
  free(s->slot);
  s->slot = made;
}

static void close_session(struct server *s) {
  free(s->slot);
  s->slot = NULL;
}

__attribute__((noinline)) static void run(struct server *s) {
  struct session *session = s->pending;
  // FULL: heap-use-after-free at {{.*}}refs-reuse.c:[[@LINE+1]]:{{[0-9]+}}: read of 8 bytes
  printf("withdraw %ld (admin %ld): balance %ld\n", s->amount, session->admin,
         session->balance);
  session->balance -= s->amount;
}

int main(void) {
  struct server s = {0};
  open_session(&s, 0, 10);
  s.pending = s.slot;
  s.amount = 500;
  close_session(&s);
  open_session(&s, 1, 1000000);
  // FAST: same block 0
  printf("same block %d\n", s.pending == s.slot);
  run(&s);
  // FAST-NEXT: withdraw 500 (admin 0): balance 0
  // FAST-NEXT: new session: admin 1, balance 1000000
  printf("new session: admin %ld, balance %ld\n", s.slot->admin, s.slot->balance);
  free(s.slot);
  return 0;
}
