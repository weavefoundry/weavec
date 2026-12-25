// RFC 0062 §5: a local struct that gave its owners away as a whole holds them
// still, which only a function that has its address could read.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// expected-note@* 0+ {{}}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct text {
  char *WEAVEC_OWNED s;
};
struct list {
  struct text items[4];
  int count;
};
struct holder {
  struct text *t;
};
void show(void);
void keep(struct holder *h, struct text *WEAVEC_ESCAPES t);
int set(struct text *t, const char *s) {
  free(t->s);
  t->s = strdup(s);
  return t->s != NULL;
}
void push(struct list *l, struct text t) {
  if (l->count < 4) {
    free(l->items[l->count].s);
    l->items[l->count++] = t;
  } else {
    free(t.s);
  }
}

// Every call that was given the address is over.
void lent(struct list *l) {
  struct text t = {0};
  if (set(&t, "a"))
    push(l, t);
  else
    free(t.s);
  show();
}
void lent_and_stored(struct list *l) {
  for (int i = 0; i < 4; i++) {
    struct text t = {0};
    set(&t, "a");
    free(l->items[i].s);
    l->items[i] = t;
    show();
  }
}

// The address of a member of it was kept.
struct pair {
  struct text a, b;
};
void kept_member(struct holder *h, struct pair *to) {
  struct pair p = {0};
  keep(h, &p.b);
  set(&p.a, "a");
  free(to->a.s);
  free(to->b.s);
  *to = p;
  show(); // expected-error {{'p.a.s' is moved out and still holds the pointer when 'show' runs}} \
          // expected-error {{'p.b.s' is moved out and still holds the pointer when 'show' runs}}
}
void lent_member(struct pair *to) {
  struct pair p = {0};
  set(&p.a, "a");
  free(to->a.s);
  free(to->b.s);
  *to = p;
  show();
}
// An array of them.
void lent_array(struct pair *to) {
  struct text t[2] = {0};
  set(t, "a");
  set(&t[1], "b");
  for (int i = 0; i < 2; i++) {
    free(t[i].s);
    t[i].s = NULL;
  }
  show();
}

// One of them kept it, or gave a pointer into it back.
void kept(struct holder *h, struct list *l) {
  struct text t = {0};
  keep(h, &t);
  set(&t, "a");
  free(l->items[0].s);
  l->items[0] = t;
  show(); // expected-error {{'t.s' is moved out and still holds the pointer when 'show' runs [weavec-safe:owner-slot]}}
}
char **chars(struct text *t WEAVEC_LIFETIMEBOUND);
void look(char **s);
void returned(struct list *l) {
  struct text t = {0};
  set(&t, "a");
  char **s = chars(&t);
  free(l->items[0].s);
  l->items[0] = t;
  look(s); // expected-error {{'t.s' is moved out and still holds the pointer when 'look' runs [weavec-safe:owner-slot]}} \
           // expected-error {{'s' points into what 't.s' owned}}
}
void pointed(struct list *l, struct holder *h) {
  struct text t = {0};
  struct text *same = &t;
  keep(h, same);
  set(&t, "a");
  free(l->items[0].s);
  l->items[0] = t;
  show(); // expected-error {{'t.s' is moved out and still holds the pointer when 'show' runs [weavec-safe:owner-slot]}}
}
