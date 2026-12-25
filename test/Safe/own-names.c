// RFC 0041 amendment 27: a function of the program with a name the library
// has too is the program's, by its definition or by a type of the program in
// its declaration; the library table's row is not for it.
// RUN: %weavec_cc -fweavec-safe -fsyntax-only -Xclang -verify %s
// RUN: %weavec_cc -O0 -fweavec-safe -DOTHER -c %s -o %t.other.o
// RUN: %weavec_cc -O0 -fweavec-safe %s %t.other.o -o %t && %t
// RUN: %weavec_cc -O2 -fweavec-safe -DOTHER -c %s -o %t.other.o
// RUN: %weavec_cc -O2 -fweavec-safe %s %t.other.o -o %t && %t
// expected-no-diagnostics
#include <weavec.h>

struct sample {
  int least, most;
};
struct queue {
  int items[4];
  int count;
};
// Of another unit: POSIX's `send` reads as many bytes as its third argument.
int send(struct queue *to, const int *item, unsigned long flags, int again);

#ifdef OTHER
int send(struct queue *to, const int *item, unsigned long flags, int again) {
  for (int i = 0; i <= again; i++)
    to->items[to->count++] = *item + (int)flags;
  return to->count;
}
#else
static void stat(int x, void *context) {
  struct sample *s = context;
  if (x < s->least)
    s->least = x;
  if (x > s->most)
    s->most = x;
}
static void each(const int *WEAVEC_COUNTED_BY(count) v, int count,
                 void (*visit)(int, void *), void *context) {
  for (int i = 0; i < count; i++)
    visit(v[i], context);
}
static int read(int from, struct sample *into, unsigned long scale) {
  into->least = from * (int)scale;
  return 0;
}

int main(void) {
  int numbers[4] = {3, 9, -2, 4};
  struct sample s = {numbers[0], numbers[0]};
  each(numbers, 4, stat, &s);
  if (s.least != -2 || s.most != 9)
    return 1;
  read(2, &s, 1000);
  if (s.least != 2000)
    return 2;
  struct queue q = {.count = 0};
  if (send(&q, &numbers[1], 100, 1) != 2 || q.items[1] != 109)
    return 3;
  return 0;
}
#endif
