// RFC 0043 amendments 130 to 132: a comparison finds which place owns the
// block of a pointer, `d->at[i] == n`, and the function empties the place; and
// what a caller knows of the pointer then.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// expected-note@* 0+ {{}}
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct dir *up;
  int v;
};
struct dir {
  struct node *WEAVEC_OWNED *WEAVEC_OWNED at;
  size_t n, cap;
  struct node *WEAVEC_OWNED top[8];
};
void look(const struct node *n);
void touch(struct dir *d);

// The last element takes its place, or the ones behind it move up.
void last_in(struct dir *d, struct node *n) {
  for (size_t i = 0; i < d->n; i++)
    if (d->at[i] == n) {
      d->at[i] = d->at[--d->n];
      d->at[d->n] = NULL;
      free(n);
      return;
    }
}
void last_before(struct dir *d, struct node *n) {
  for (size_t i = 0; i < d->n; i++) {
    if (d->at[i] != n)
      continue;
    d->at[i] = d->at[d->n - 1];
    d->at[--d->n] = NULL;
    free(n);
    return;
  }
}
struct node *WEAVEC_OWNED moved_up(struct dir *d, struct node *n) {
  for (size_t i = 0; i < d->n; i++)
    if (n == d->at[i]) {
      memmove(&d->at[i], &d->at[i + 1], (d->n - i - 1) * sizeof *d->at);
      d->n--;
      return n;
    }
  return NULL;
}
void emptied(struct dir *d, struct node *n, size_t i) {
  if (i < 8 && d->top[i] == n) {
    d->top[i] = NULL;
    free(n);
  }
}
// (The array is one that a reference leads to.)
void through_reference(struct node *n) {
  struct dir *d = n->up;
  if (!d)
    return;
  for (size_t i = 0; i < d->n; i++)
    if (d->at[i] == n) {
      memmove(&d->at[i], &d->at[i + 1], (d->n - i - 1) * sizeof *d->at);
      d->n--;
      free(n);
      return;
    }
}
// (With no comparison, a local that borrows.)
void by_index(struct dir *d, size_t i) {
  struct node *n = d->at[i];
  memmove(&d->at[i], &d->at[i + 1], (d->n - i - 1) * sizeof *d->at);
  d->n--;
  free(n);
}

// Nothing empties the place, or another place, or one that is not known to be
// the same any more.
void only_freed(struct dir *d, struct node *n, size_t i) {
  if (d->at[i] == n)
    free(n); // expected-error {{'n' is given up while 'd->at[i]' still owns its block}}
}
void only_looked(struct dir *d, struct node *n, size_t i) {
  if (d->at[i] == n)
    look(n);
  d->at[i] = NULL;
  free(n); // expected-error {{'n' is given up while 'd->at[i]' still owns its block}}
}
void other_index(struct dir *d, struct node *n, size_t i) {
  if (d->at[i] == n) {
    i++;
    d->at[i] = NULL;
    free(n); // expected-error {{'n' is given up while 'd->at[i]' still owns its block}}
  }
}
void other_element(struct dir *d, struct node *n, size_t i, size_t j) {
  if (d->at[i] == n) {
    d->at[j] = NULL;
    free(n); // expected-error {{'n' is given up while 'd->at[i]' still owns its block}}
  }
}
void not_equal(struct dir *d, struct node *n, size_t i) {
  if (d->at[i] != n) {
    d->at[i] = NULL;
    free(n); // expected-error {{'n' is released by 'free' and is not an owner}}
  }
}
void changed_between(struct dir *d, struct node *n, size_t i) {
  if (d->at[i] == n) {
    touch(d);
    d->at[i] = NULL;
    free(n); // expected-error {{'n' was taken from 'd' before the call to 'touch'}} expected-error {{'n' is given up while 'd->at[i]' still owns its block}}
  }
}
void twice(struct dir *d, struct node *n, size_t i) {
  if (d->at[i] == n) {
    d->at[i] = NULL;
    free(n);
    free(n); // expected-error {{'n' is used after it was released by 'free'}}
  }
}
void lost(struct dir *d, struct node *n, size_t i) {
  if (d->at[i] == n)
    d->at[i] = NULL;
} // expected-error {{returning while 'n' may still own its block}}

// What a caller knows: with which results the node is gone, in another array,
// or where it was.
static int drop(struct dir *d, struct node *n) {
  for (size_t i = 0; i < 8; i++)
    if (d->top[i] == n) {
      d->top[i] = NULL;
      free(n);
      return 1;
    }
  return 0;
}
static int move(struct dir *d, struct dir *to, struct node *n) {
  for (size_t i = 0; i < 8; i++)
    if (d->top[i] == n) {
      d->top[i] = NULL;
      free(to->top[0]);
      to->top[0] = n;
      return 1;
    }
  return 0;
}
int still_there(struct dir *d, struct node *n) {
  if (drop(d, n))
    return 0;
  return n->v;
}
int tested_later(struct dir *d, struct node *n) {
  int gone = drop(d, n);
  return gone ? 0 : n->v;
}
int in_the_other(struct dir *d, struct dir *to, struct node *n) {
  move(d, to, n);
  return n->v;
}
int dropped(struct dir *d, struct node *n) {
  if (!drop(d, n))
    return 0;
  return n->v; // expected-error {{'n' is used after it was released by 'drop'}}
}
int not_tested(struct dir *d, struct node *n) {
  drop(d, n);
  return n->v; // expected-error {{'n' is used after it was released by 'drop'}}
}
int by_another_name(struct dir *d, struct node *n) {
  struct node *m = n;
  drop(d, m);
  return n->v; // expected-error {{weavec-safe:stale-borrow}}
}
int moved_then_freed(struct dir *d, struct dir *to, struct node *n) {
  if (!move(d, to, n))
    return 0;
  free(to->top[0]);
  to->top[0] = NULL;
  return n->v; // expected-error {{weavec-safe:stale-borrow}}
}
int cleared_between(struct dir *d) {
  struct node *n = d->top[1];
  if (!n)
    return 0;
  int gone = drop(d, n);
  for (int i = 0; i < 8; i++) {
    free(d->top[i]);
    d->top[i] = NULL;
  }
  return gone ? 0 : n->v; // expected-error {{weavec-safe:stale-borrow}}
}
