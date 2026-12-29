// RFC 0043 amendment 229: the ways in which elements leave a table, as in
// test/Safe/ownership-table-filters.c: what stays is what is counted, and the
// rest of the table is empty.
// RUN: %weavec_cc -std=gnu17 -g -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --implicit-check-not=BAD
// RUN: %weavec_cc -std=gnu17 -g -O1 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full | FileCheck %s --implicit-check-not=BAD
// RUN: %weavec_cc -std=gnu17 -g -O0 -fweavec-safe %s -o %t.debug
// RUN: %t.debug | FileCheck %s --implicit-check-not=BAD
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct Rec {
  char *WEAVEC_OWNED name;
  int pos;
} Rec;
typedef struct {
  Rec * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n, cap, moves;
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) pos;
} Tab;
typedef struct {
  Rec *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n, cap, moves;
} Val;
WEAVEC_UNSAFE void drop(Rec *WEAVEC_OWNED r) {
  free(r->name);
  free(r);
}
int at;
int is(const Rec *r) { return r->pos == at; }
void swap1(Tab *t, int i) {
  drop(t->at[i]);
  int last = t->n - 1;
  if (i != last) {
    t->at[i] = t->at[last];
    t->at[i]->pos = i;
  }
  t->at[last] = NULL;
  t->n = last;
}
void swap2(Tab *t, int i) {
  drop(t->at[i]);
  int last = t->n - 1;
  if (i != last) {
    t->moves++;
    t->at[i] = t->at[last];
  }
  t->at[last] = NULL;
  t->n = last;
}
void swap3(Tab *t, int i) {
  drop(t->at[i]);
  int last = t->n - 1;
  if (i != last) {
    Rec *m = t->at[last];
    t->at[i] = m;
    m->pos = i;
  }
  t->at[last] = NULL;
  t->n = last;
}
void swap4(Tab *t, int i) {
  drop(t->at[i]);
  int last = t->n - 1;
  if (i != last) {
    Rec *m = t->at[last];
    m->pos = i;
    t->at[i] = m;
  }
  t->at[last] = NULL;
  t->n = last;
}
void swap5(Tab *t, int i) {
  Rec *r = t->at[i];
  Rec *last = t->at[t->n - 1];
  t->at[i] = last;
  last->pos = i;
  t->at[t->n - 1] = NULL;
  t->n--;
  drop(r);
}
void swap6(Tab *t, int i) {
  Rec *r = t->at[i];
  t->n--;
  if (i < t->n) {
    t->at[i] = t->at[t->n];
    t->at[i]->pos = r->pos;
  }
  t->at[t->n] = NULL;
  drop(r);
}
void swap7(Tab *t, int i) {
  drop(t->at[i]);
  int last = t->n - 1;
  if (i != last) {
    t->at[i] = t->at[last];
    t->pos[t->at[i]->pos] = i;
  }
  t->at[last] = NULL;
  t->n = last;
}
void move8(Val *t, int i) {
  free(t->at[i].name);
  int last = t->n - 1;
  if (i != last) {
    t->at[i] = t->at[last];
    t->at[i].pos = i;
  }
  t->at[last] = (Rec){0};
  t->n = last;
}
void move9(Val *t, int i) {
  free(t->at[i].name);
  if (i != t->n - 1)
    t->at[i] = t->at[t->n - 1];
  memset(&t->at[t->n - 1], 0, sizeof *t->at);
  t->n--;
}
void move10(Val *t, int i) {
  Rec *r = &t->at[i];
  free(r->name);
  int last = t->n - 1;
  if (i != last)
    *r = t->at[last];
  memset(&t->at[last], 0, sizeof *r);
  t->n--;
}
void move11(Val *t, int i) {
  Rec *r = &t->at[i];
  free(r->name);
  Rec *l = &t->at[t->n - 1];
  if (r != l)
    *r = *l;
  memset(l, 0, sizeof *l);
  t->n--;
}
void move12(Val *t, int i) {
  free(t->at[i].name);
  t->at[i].name = NULL;
  if (--t->n != i) {
    t->at[i] = t->at[t->n];
    t->at[t->n].name = NULL;
  }
}
void swap13(Tab *t, int i) {
  drop(t->at[i]);
  t->at[i] = NULL;
  if (--t->n != i) {
    t->at[i] = t->at[t->n];
    t->at[t->n] = NULL;
  }
}
void swap14(Tab *t, int i) {
  Rec *r = t->at[i];
  if (i < --t->n) {
    t->at[i] = t->at[t->n];
    t->at[i]->pos = i;
  }
  t->at[t->n] = NULL;
  free(r->name);
  free(r);
}
void swap15(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(t->at[i])) {
      drop(t->at[i]);
      continue;
    }
    t->at[w++] = t->at[i];
  }
  for (int i = w; i < t->n; i++)
    t->at[i] = NULL;
  t->n = w;
}
void swap16(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(t->at[i]))
      drop(t->at[i]);
    else
      t->at[w++] = t->at[i];
  }
  while (t->n > w)
    t->at[--t->n] = NULL;
}
void swap17(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(t->at[i]))
      drop(t->at[i]);
    else
      t->at[w++] = t->at[i];
  }
  t->n = w;
}
void swap18(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(t->at[i])) {
      drop(t->at[i]);
      continue;
    }
    t->at[w++] = t->at[i];
  }
  t->n = w;
}
void swap19(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(t->at[i])) {
      drop(t->at[i]);
      continue;
    }
    if (w != i)
      t->at[w] = t->at[i];
    w++;
  }
  t->n = w;
}
void swap20(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    Rec *r = t->at[i];
    if (is(r)) {
      drop(r);
      continue;
    }
    t->at[w++] = r;
  }
  t->n = w;
}
void swap21(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    Rec *r = t->at[i];
    if (is(r))
      drop(r);
    else
      t->at[w++] = r;
  }
  t->n = w;
}
void swap22(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (!is(t->at[i])) {
      t->at[w++] = t->at[i];
    } else {
      drop(t->at[i]);
    }
  }
  t->n = w;
}
void swap23(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(t->at[i]))
      drop(t->at[i]);
    else
      t->at[w++] = t->at[i];
  }
  memset(&t->at[w], 0, (size_t)(t->n - w) * sizeof *t->at);
  t->n = w;
}
void move24(Val *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(&t->at[i]))
      free(t->at[i].name);
    else
      t->at[w++] = t->at[i];
  }
  t->n = w;
}
void move25(Val *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    Rec *r = &t->at[i];
    if (is(r)) {
      free(r->name);
      continue;
    }
    t->at[w++] = *r;
  }
  t->n = w;
}
void move26(Val *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(&t->at[i])) {
      free(t->at[i].name);
      continue;
    }
    if (w != i)
      t->at[w] = t->at[i];
    w++;
  }
  t->n = w;
}
void move27(Val *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(&t->at[i]))
      free(t->at[i].name);
    else
      t->at[w++] = t->at[i];
  }
  for (int i = w; i < t->n; i++)
    t->at[i] = (Rec){0};
  t->n = w;
}
void swap28(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    Rec *r = t->at[i];
    t->at[i] = NULL;
    if (is(r))
      drop(r);
    else
      t->at[w++] = r;
  }
  t->n = w;
}
void move29(Val *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    Rec *r = &t->at[i];
    if (is(r)) {
      free(r->name);
      continue;
    }
    t->at[w++] = *r;
  }
  t->n = w;
}
void move30(Val *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    Rec *r = &t->at[i];
    if (is(r))
      free(r->name);
    else
      t->at[w++] = *r;
  }
  t->n = w;
}
void move31(Val *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    Rec *r = &t->at[i];
    if (is(r)) {
      free(r->name);
      continue;
    }
    if (w != i)
      t->at[w] = *r;
    w++;
  }
  t->n = w;
}
void move32(Val *t, int i) {
  Rec *r = &t->at[i];
  free(r->name);
  *r = t->at[--t->n];
}
void move33(Val *t, int i) {
  Rec *r = &t->at[i], *l = &t->at[t->n - 1];
  free(r->name);
  if (r != l)
    *r = *l;
  l->name = NULL;
  t->n--;
}
void move34(Val *t, int i) {
  Rec *r = &t->at[i];
  free(r->name);
  Rec *l = &t->at[--t->n];
  *r = *l;
}
void swap35(Tab *t, int i) {
  int m = 0;
  Rec *s = NULL;
  drop(t->at[i]);
  m = t->n - 1;
  if (i != m) {
    s = t->at[m];
    t->at[i] = s;
  }
  t->at[m] = NULL;
  t->n = m;
}
void swap36(Tab *t, int i) {
  int m = 0;
  Rec *s = NULL;
  drop(t->at[i]);
  m = t->n - 1;
  if (i != m) {
    s = t->at[m];
    s->pos = i;
    t->at[i] = s;
  }
  t->at[m] = NULL;
  t->n = m;
}
WEAVEC_UNSAFE static void runTab(const char *what, void (*fn)(Tab *, int),
                                 void (*all)(Tab *), int i) {
  Tab t = {.at = calloc(4, sizeof(Rec *)),
           .n = 3,
           .cap = 4,
           .pos = calloc(4, sizeof(int))};
  for (int k = 0; k < 3; k++) {
    t.at[k] = calloc(1, sizeof(Rec));
    t.at[k]->name = strdup("a");
    t.at[k]->name[0] = (char)('a' + k);
    t.at[k]->pos = k;
  }
  at = i;
  if (fn)
    fn(&t, i);
  else
    all(&t);
  int bad = t.n != 2, sum = 0;
  for (int k = 0; k < 4; k++)
    bad += k < t.n ? t.at[k] == NULL : t.at[k] != NULL;
  for (int k = 0; k < t.n && !bad; k++)
    sum += t.at[k]->name[0];
  if (bad || sum != 'a' + 'b' + 'c' - ('a' + i))
    printf("BAD %s %d\n", what, i);
  for (int k = 0; k < t.n; k++)
    drop(t.at[k]);
  free(t.at);
  free(t.pos);
}
WEAVEC_UNSAFE static void runVal(const char *what, void (*fn)(Val *, int),
                                 void (*all)(Val *), int i) {
  Val t = {.at = calloc(4, sizeof(Rec)), .n = 3, .cap = 4};
  for (int k = 0; k < 3; k++) {
    t.at[k].name = strdup("a");
    t.at[k].name[0] = (char)('a' + k);
    t.at[k].pos = k;
  }
  at = i;
  if (fn)
    fn(&t, i);
  else
    all(&t);
  int bad = t.n != 2, sum = 0;
  for (int k = 0; k < 4; k++)
    bad += k < t.n ? t.at[k].name == NULL : t.at[k].name != NULL;
  for (int k = 0; k < t.n && !bad; k++)
    sum += t.at[k].name[0];
  if (bad || sum != 'a' + 'b' + 'c' - ('a' + i))
    printf("BAD %s %d\n", what, i);
  for (int k = 0; k < t.n; k++)
    free(t.at[k].name);
  free(t.at);
}
int main(void) {
  for (int i = 0; i < 3; i++) {
    runTab("swap1", swap1, NULL, i);
    runTab("swap2", swap2, NULL, i);
    runTab("swap3", swap3, NULL, i);
    runTab("swap4", swap4, NULL, i);
    runTab("swap5", swap5, NULL, i);
    runTab("swap6", swap6, NULL, i);
    runTab("swap7", swap7, NULL, i);
    runTab("swap13", swap13, NULL, i);
    runTab("swap14", swap14, NULL, i);
    runTab("swap15", NULL, swap15, i);
    runTab("swap16", NULL, swap16, i);
    runTab("swap17", NULL, swap17, i);
    runTab("swap18", NULL, swap18, i);
    runTab("swap19", NULL, swap19, i);
    runTab("swap20", NULL, swap20, i);
    runTab("swap21", NULL, swap21, i);
    runTab("swap22", NULL, swap22, i);
    runTab("swap23", NULL, swap23, i);
    runTab("swap28", NULL, swap28, i);
    runTab("swap35", swap35, NULL, i);
    runTab("swap36", swap36, NULL, i);
    runVal("move8", move8, NULL, i);
    runVal("move9", move9, NULL, i);
    runVal("move10", move10, NULL, i);
    runVal("move11", move11, NULL, i);
    runVal("move12", move12, NULL, i);
    runVal("move24", NULL, move24, i);
    runVal("move25", NULL, move25, i);
    runVal("move26", NULL, move26, i);
    runVal("move27", NULL, move27, i);
    runVal("move29", NULL, move29, i);
    runVal("move30", NULL, move30, i);
    runVal("move31", NULL, move31, i);
    runVal("move32", move32, NULL, i);
    runVal("move33", move33, NULL, i);
    runVal("move34", move34, NULL, i);
  }
  // CHECK: done
  puts("done");
  return 0;
}
