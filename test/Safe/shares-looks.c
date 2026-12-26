// RFC 0064 amendment 11: what a share pointed to may be looked at after its
// count went down, until another could be given up.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// expected-note@* {{explains this rule}}
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct g {
  unsigned WEAVEC_REFCOUNT refs;
  int v;
  char *WEAVEC_OWNED name;
};
struct f {
  pthread_mutex_t lock;
  unsigned WEAVEC_REFCOUNT refs;
  int v;
};
void other(void);
static void drop(struct g *WEAVEC_OWNED g) {
  free(g->name);
  free(g);
}

void lastLater(struct f *WEAVEC_OWNED f) {
  pthread_mutex_lock(&f->lock);
  bool last = --f->refs == 0;
  pthread_mutex_unlock(&f->lock);
  if (last)
    free(f);
}
void countLater(struct f *WEAVEC_OWNED f) {
  pthread_mutex_lock(&f->lock);
  unsigned left = --f->refs;
  pthread_mutex_unlock(&f->lock);
  if (left == 0)
    free(f);
}
void leaves(struct f *WEAVEC_OWNED f) {
  pthread_mutex_lock(&f->lock);
  if (--f->refs > 0) {
    pthread_mutex_unlock(&f->lock);
    return;
  }
  pthread_mutex_unlock(&f->lock);
  free(f);
}
void readAgain(struct f *WEAVEC_OWNED f) {
  pthread_mutex_lock(&f->lock);
  f->refs--;
  bool none = f->refs == 0;
  pthread_mutex_unlock(&f->lock);
  if (!none)
    return;
  free(f);
}
int looks(struct g *WEAVEC_OWNED g) {
  bool last = --g->refs == 0;
  printf("%d", g->v);
  int v = g->v;
  if (last)
    drop(g);
  return v;
}

int unlocked(struct f *WEAVEC_OWNED f) {
  pthread_mutex_lock(&f->lock);
  bool last = --f->refs == 0; // expected-note {{given up here}}
  pthread_mutex_unlock(&f->lock);
  int v = f->v; // expected-error {{'f' is used after it may have been given up by '--f->refs'}}
  if (last)
    free(f);
  return v;
}
void called(struct g *WEAVEC_OWNED g) {
  g->refs--; // expected-note {{given up here}}
  other();
  if (g->refs == 0) // expected-error {{'g' is used after it may have been given up by 'g->refs--'}}
    drop(g);
}
void second(struct g *WEAVEC_OWNED g, struct g *WEAVEC_OWNED h) {
  bool last = --g->refs == 0; // expected-note {{given up here}}
  if (--h->refs == 0)
    drop(h);
  g->v = 1; // expected-error {{'g' is used after it may have been given up by '--g->refs'}}
  if (last)
    drop(g);
}
void parts(struct g *WEAVEC_OWNED g) {
  bool last = --g->refs == 0; // expected-note {{given up here}}
  free(g->name); // expected-error {{'g' is used after it may have been given up by '--g->refs'}}
  if (last)
    free(g);
}
void otherwise(struct g *WEAVEC_OWNED g) {
  bool last = --g->refs == 0; // expected-note {{'g' is the last share where '--g->refs' is 0}}
  if (!last)
    drop(g); // expected-error {{'g' is used after it was given up by '--g->refs'}}
}
// expected-error@-1 {{returning while 'g' may still own its block, when 'last' is true}}
// expected-note@-2 {{release 'g', return it}}
