// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -w -ferror-limit=0 %s 2>&1 | grep note: | FileCheck %s
//
// RFC 0071: `index-bound`. An index that is never below its declared bound, or
// that is not in the last turn of its loop, is an error; one that is right on
// some path is not.

// CHECK: note: a bound says how many elements there is room for, not how many are in use: if 'items' has room for 'cap' of them, declare it 'WEAVEC_COUNTED_BY(cap)'
// CHECK: note: the last one is at 'n - 1'; if there is room for more, let the bound say how many
// CHECK: note: the last one is at 't->len - 1'; a NUL that is stored after a text is an element too, which the count has to include
// CHECK: note: let the loop go on only while 'i < n'
// CHECK: note: let the loop go on only while 'i + 1 < n'
// CHECK: note: the elements are 0 to 3
// CHECK: note: 'e' is an end, which is only compared; read the elements before it, from the start
// CHECK: note: the elements are 0 to 1
// CHECK: note: the count is of bytes: divide it by the size of an element
// CHECK: note: count the new element before it is stored: 'v->n++; v->a[v->n - 1] = ...;'

#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(len) items;
  size_t len, cap;
};
struct text {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(len) s;
  size_t len;
};
struct fixed {
  int a[4];
  int n;
  int tail[1];
};
struct words {
  int *WEAVEC_SIZED_BY(bytes) w;
  size_t bytes;
};
void b1(struct vec *v, int x) {
// expected-error@+1 {{'v->items[v->len++]' is always out of bounds: 'items' has 'v->len' elements [weavec-safe:index-bound]}}
  v->items[v->len++] = x;
}
void b2(struct vec *v, int x) {
// expected-error@+1 {{'v->items[v->len]' is always out of bounds: 'items' has 'v->len' elements [weavec-safe:index-bound]}}
  v->items[v->len] = x;
  v->len++;
}
int b3(int *WEAVEC_COUNTED_BY(n) a, size_t n) {
// expected-error@+1 {{'a[n]' is always out of bounds: 'a' has 'n' elements [weavec-safe:index-bound]}}
  return a[n];
}
int b4(int *WEAVEC_COUNTED_BY(n) a, size_t n) {
// expected-error@+1 {{'a[n + 1]' is always out of bounds: 'a' has 'n' elements [weavec-safe:index-bound]}}
  return a[n + 1];
}
void b5(struct text *t) {
// expected-error@+1 {{'t->s[t->len]' is always out of bounds: 's' has 't->len' elements [weavec-safe:index-bound]}}
  t->s[t->len] = 0;
}
int b6(int *WEAVEC_COUNTED_BY(n) a, int n) {
  int s = 0;
  for (int i = 0; i <= n; i++)
// expected-error@+1 {{'a[i]' is out of bounds in the last turn of its loop, which goes on while 'i <= n': 'a' has 'n' elements [weavec-safe:index-bound]}}
    s += a[i];
  return s;
}
int b7(int *WEAVEC_COUNTED_BY(n) a, int n) {
  int s = 0;
  for (int i = 0; i < n; i++) {
// expected-error@+1 {{'a[i + 1]' is out of bounds in the last turn of its loop, which goes on while 'i < n': 'a' has 'n' elements [weavec-safe:index-bound]}}
    if (a[i] > a[i + 1])
      s++;
  }
  return s;
}
int b8(void) {
  int a[4] = {0};
  int s = 0;
  for (int i = 0; i <= 4; i++)
// expected-error@+1 {{'a[i]' is out of bounds in the last turn of its loop, which goes on while 'i <= 4': 'a' has 4 elements [weavec-safe:index-bound]}}
    s += a[i];
  return s;
}
int b9(struct fixed *f) {
// expected-error@+1 {{'f->a[4]' is always out of bounds: 'a' has 4 elements [weavec-safe:index-bound]}}
  return f->a[4];
}
int b10(int *WEAVEC_COUNTED_BY(4) p) {
// expected-error@+2 {{'p[4]' is always out of bounds: 'p' has 4 elements [weavec-safe:index-bound]}}
// expected-error@+1 {{'p[-1]' is always out of bounds: 'p' has 4 elements [weavec-safe:index-bound]}}
  return p[4] + p[-1];
}
int b11(struct vec *v) {
  int s = 0;
  for (size_t i = 0; i <= v->len; i++) {
// expected-error@+1 {{'v->items[i]' is out of bounds in the last turn of its loop, which goes on while 'i <= v->len': 'items' has 'v->len' elements [weavec-safe:index-bound]}}
    printf("%d", v->items[i]);
    s++;
  }
  return s;
}
int b12(const char *s, const char *WEAVEC_COUNTED_BY(0) e) {
// expected-error@+1 {{'*e' is always out of bounds: 'e' has 0 elements [weavec-safe:index-bound]}}
  return s == e ? *e : 0;
}
int b13(int *WEAVEC_SIZED_BY(8) p) {
// expected-error@+1 {{'p[2]' is always out of bounds: 'p' has 8 bytes [weavec-safe:index-bound]}}
  return p[2];
}
int b14(struct words *w) {
// expected-error@+1 {{'w->w[w->bytes]' is always out of bounds: 'w' has 'w->bytes' bytes [weavec-safe:index-bound]}}
  return w->w[w->bytes];
}
// (A conversion to 32 bits is taken to keep the number; to fewer, not.)
void b15(struct vec *v) {
// expected-error@+1 {{'v->items[(int)v->len]' is always out of bounds: 'items' has 'v->len' elements [weavec-safe:index-bound]}}
  v->items[(int)v->len] = 1;
}
void g18(struct vec *v) {
  v->items[(unsigned char)v->len] = 1;
}

int g1(int *WEAVEC_COUNTED_BY(n) a, size_t n) {
  n--;
  return a[n];
}
int g2(int *WEAVEC_COUNTED_BY(n) a, size_t n) {
  int *e = &a[n];
  int s = 0;
  while (a < e)
    s += *a++;
  return s;
}
int g3(int *WEAVEC_COUNTED_BY(n) a, size_t n) {
  int s = 0;
  while (n-- > 0)
    s += a[n];
  return s;
}
int g4(struct vec *v) {
  return v->items[v->len - 1];
}
int g5(struct vec *v) {
  return v->items[--v->len];
}
int g6(int *WEAVEC_COUNTED_BY(n) a, int n) {
  int s = 0;
  for (int i = 0; i <= n; i++) {
    if (i == n || a[i] == 0) {
      s++;
    }
  }
  return s;
}
int g7(int *WEAVEC_COUNTED_BY(n) a, int n) {
  int s = 0;
  for (int i = 0; i <= n; i++) {
    if (i == n)
      break;
    s += a[i];
  }
  return s;
}
int g8(int *WEAVEC_COUNTED_BY(n) a, int n) {
  int s = 0;
  for (int i = 0; i < n - 1; i++)
    s += a[i + 1] - a[i];
  for (int i = 1; i <= n; i++)
    s += a[i - 1];
  for (int i = 1; i <= n; i++)
    s += i < n ? a[i] : 0;
  return s;
}
int g9(struct fixed *f, int i) {
  return f->tail[1 + 0 * i] + f->tail[1];
}
int g10(int *WEAVEC_COUNTED_BY(4) p) {
  p++;
  return p[-1] + (sizeof(int) > 4 ? p[4] : 0) + (int)sizeof(p[9]);
}
int g11(struct vec *v, struct vec *w) {
  return v->items[w->len];
}
void g12(struct vec *v, struct vec *w);
int g13(struct vec *v, struct vec *w) {
  int s = 0;
  for (size_t i = 0; i <= v->len; i++) {
    g12(v, w);
    s += v->items[i];
  }
  return s;
}
int g14(void) {
  int a[4] = {0};
  int *p = &a[4];
  int *q = a + 4;
  return p == q;
}
int g15(struct vec *v, int x) {
  v->len++;
  return v->items[v->len - 1] = x;
}
int m[3][4];
int g16(void) {
  int s = 0;
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 4; j++)
      s += m[i][j];
  return s;
}
int g17(void) {
  int s = 0;
  for (int i = 0; i < 4; i++)
    for (int j = 0; j < 3; j++)
      s += m[i][j];
  return s;
}
struct plain {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) a;
  int n;
};
int append(struct plain *v, int x) {
  int *grown = realloc(v->a, (size_t)(v->n + 1) * sizeof *grown);
  if (grown == NULL)
    return -1;
  v->a = grown;
  v->a[v->n++] = x; // expected-error {{'v->a[v->n++]' is always out of bounds: 'a' has 'v->n' elements [weavec-safe:index-bound]}}
  return 0;
}
int append_counted(struct plain *v, int x) {
  int *grown = realloc(v->a, (size_t)(v->n + 1) * sizeof *grown);
  if (grown == NULL)
    return -1;
  v->a = grown;
  v->n++;
  v->a[v->n - 1] = x;
  return 0;
}
