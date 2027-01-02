// The lists of <weavec/queue.h> own their nodes: the macros are accepted, and
// what is wrong around them is an error (RFC 0043, amendment 151).
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// RUN: %weavec_cc -std=gnu99 -fsyntax-only -fweavec-safe -Wall -Wextra -ferror-limit=0 -Xclang -verify %s
// expected-note@* 1+ {{explains this rule}}
// expected-note@* {{carry a fix}}
#include <stdlib.h>
#include <string.h>
#include <weavec/queue.h>

struct task {
  int id, wait;
  TAILQ_ENTRY(task) link;
};
TAILQ_HEAD(tasks, task);
struct sched {
  struct tasks ready, waiting;
};
struct name {
  char *WEAVEC_OWNED text;
  SLIST_ENTRY(name) next;
};
SLIST_HEAD(names, name);

void tick(struct sched *WEAVEC_ESCAPES s) {
  struct task *t, *next;
  TAILQ_FOREACH_SAFE(t, &s->waiting, link, next)
    if (--t->wait == 0) {
      TAILQ_REMOVE(&s->waiting, t, link);
      TAILQ_INSERT_TAIL(&s->ready, t, link);
    }
}

struct name *lookup(struct names *l, const char *text) {
  struct name *n;
  SLIST_FOREACH(n, l, next)
    if (strcmp(n->text, text) == 0)
      return n;
  if ((n = calloc(1, sizeof *n)) == NULL || (n->text = strdup(text)) == NULL)
    abort();
  SLIST_INSERT_HEAD(l, n, next);
  return n;
}

void lost(struct sched *WEAVEC_ESCAPES s, int id) {
  struct task *t = calloc(1, sizeof *t);
  if (t == NULL)
    return;
  t->id = id;
  if (id < 0)
    return; // expected-error {{returning while 't' may still own its block}} expected-note {{choice: write 'free(t);' before the 'return'}}
  TAILQ_INSERT_TAIL(&s->ready, t, link);
}

void taken_only(struct sched *s) {
  struct task *t = TAILQ_FIRST(&s->ready); // expected-note {{'t' owns a block since here}}
  if (t != NULL)
    TAILQ_REMOVE(&s->ready, t, link);
} // expected-error {{'t' goes out of scope while it may still own its block}}

void still_in(struct sched *s) {
  struct task *t = TAILQ_FIRST(&s->ready); // expected-note {{fix (certain): write 's->ready.tqh_first = NULL;' next}}
  free(t); // expected-error {{'t->link.tqe_next' may still own its block when 't' is released}} expected-note {{release 't->link.tqe_next' first}}
} // expected-error {{'s->ready.tqh_first' is left moved when 'still_in' returns}}

void used(struct sched *s) {
  struct task *t = TAILQ_FIRST(&s->ready);
  if (t == NULL)
    return;
  TAILQ_REMOVE(&s->ready, t, link);
  free(t); // expected-note {{released here}}
  t->id = 0; // expected-error {{'t' is used after it was released by 'free'}}
}

void walked(struct sched *s) {
  struct task *t;
  TAILQ_FOREACH(t, &s->ready, link) { // expected-error {{'t' is used after it was released by 'free'}}
    TAILQ_REMOVE(&s->ready, t, link);
    free(t); // expected-note {{released here}}
  }
}

void two_lists(struct sched *WEAVEC_ESCAPES s) {
  struct task *t = calloc(1, sizeof *t);
  if (t == NULL)
    return;
  TAILQ_INSERT_TAIL(&s->ready, t, link); // expected-note {{moved here: that place owns the block now}}
  TAILQ_INSERT_TAIL(&s->waiting, t, link); // expected-error {{'t' is given up again after it was moved into 's->ready.tqh_last->link.tqe_next'}}
}
