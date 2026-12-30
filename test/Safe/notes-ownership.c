// What the notes of ownership's errors propose where the first idea would be
// wrong (RFC 0043 amendments 209 and 210, RFC 0061 amendment 53).
// RUN: rm -rf %t && split-file %s %t
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -fno-caret-diagnostics %t/cause.c 2>&1 | FileCheck %s --check-prefix=CAUSE --implicit-check-not=error:
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -fno-caret-diagnostics %t/share.c 2>&1 | FileCheck %s --check-prefix=SHARE --implicit-check-not=error:
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -fno-caret-diagnostics %t/user.c 2>&1 | FileCheck %s --check-prefix=USER --implicit-check-not=error:
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -fno-caret-diagnostics %t/moved.c 2>&1 | FileCheck %s --check-prefix=MOVED --implicit-check-not=error:

// (Not that '*at' may still own the block, which is so only where the paths are
// read together.)
// CAUSE: error: 'c->q' may still own its block when 'c' is released [weavec-safe:owner-leak]
// CAUSE: note: release 'c->q' first: 'free(c->q);'

// ('buf_free' puts the block back in the list that is walked.)
// SHARE: error: 'p' is released by 'free', and it is one share of its block: others may have one [weavec-safe:owner-count]
// SHARE: note: give up the share: 'buf_free(p);'; or, as that may put the block back in a list, release it here if this was the last: 'if (--p->refs == 0)

// (The other callback of the type only reads what it is given.)
// USER: error: 'g' is released by 'free' and is not an owner [weavec-safe:owner-source]
// USER: note: choice: 'on_event' is called through a pointer of the same type and only reads what it is given: leave the block to what owns it, and release it there

// (And no second error, that the node after it is lost.)
// MOVED: error: 'c' is passed to 'clear_response' while 'c->next' was moved out of it and not assigned [weavec-safe:owner-moved]
// MOVED: note: choice: write 'c->next = NULL;' next

//--- cause.c
#include <stdlib.h>
#include <weavec.h>
struct conn {
  struct conn *WEAVEC_OWNED next;
  struct tab *t;
  char *WEAVEC_OWNED q;
};
struct tab {
  struct conn *WEAVEC_OWNED head;
};
void conn_free(struct conn *c) {
  struct conn **at = &c->t->head;
  while (*at && *at != c)
    at = &(*at)->next;
  if (!*at)
    return;
  *at = c->next;
  free(c);
}
//--- share.c
#include <stdlib.h>
#include <weavec.h>
struct pool;
struct buf {
  struct buf *WEAVEC_OWNED next;
  struct pool *pool;
  unsigned refs WEAVEC_REFCOUNT;
};
struct pool {
  struct buf *WEAVEC_OWNED free;
};
void buf_free(struct buf *WEAVEC_OWNED p) {
  if (!p || --p->refs > 0)
    return;
  struct pool *pool = p->pool;
  if (!pool) {
    free(p);
    return;
  }
  p->next = pool->free;
  pool->free = p;
}
void pool_destroy(struct pool *pool) {
  struct buf *p = pool->free;
  while (p) {
    struct buf *next = p->next;
    free(p);
    p = next;
  }
  pool->free = NULL;
}
//--- user.c
#include <stdlib.h>
#include <weavec.h>
typedef void (*event_fn)(int event, void *user);
struct sock {
  event_fn on_event, on_closed;
  void *user;
};
struct get {
  int got;
};
static void on_event(int event, void *user) {
  struct get *g = user;
  g->got += event;
}
static void on_closed(int event, void *user) {
  (void)event;
  struct get *g = user;
  free(g);
}
void sock_init(struct sock *s, void *WEAVEC_ESCAPES user) {
  s->on_event = on_event;
  s->on_closed = on_closed;
  s->user = user;
}
void sock_raise(struct sock *s) { s->on_event(1, s->user); }
void sock_close(struct sock *s) { s->on_closed(0, s->user); }
//--- moved.c
#include <stdlib.h>
#include <weavec.h>
struct server;
struct conn {
  struct conn *WEAVEC_OWNED next;
  struct conn *prev;
  struct server *srv;
  char *WEAVEC_OWNED response;
};
struct server {
  struct conn *WEAVEC_OWNED conns;
};
static void clear_response(struct conn *c) {
  if (c->next == c)
    abort();
  free(c->response);
  c->response = NULL;
}
static void conn_free(struct conn *c) {
  struct server *srv = c->srv;
  if (c->prev)
    c->prev->next = c->next;
  else
    srv->conns = c->next;
  if (c->next)
    c->next->prev = c->prev;
  clear_response(c);
  free(c);
}
void conn_close(struct conn *c) { conn_free(c); }
