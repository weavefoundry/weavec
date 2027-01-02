// RFC 0061, amendment 90: a call through a pointer ends what was taken from the
// object that it is given, unless the pointer's type says that it preserves it.
// 'weavec fix' writes so where each function that is given to such a pointer,
// in any file, releases nothing of it, and on those functions; of a type that
// is given one which does, it stays a choice.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . -- -std=gnu17 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=BUS < %t/bus.h
// RUN: FileCheck %s --check-prefix=MAIN < %t/main.c
// RUN: cd %t && not env WEAVEC_CACHE_DIR=%t/cache %weavec check . -- -std=gnu17 | FileCheck %s --check-prefix=CHECK --implicit-check-not=error:
// FIX: 4 errors before, 2 after
// BUS: typedef void (*Visit)(Bus *WEAVEC_PRESERVES bus, Part *WEAVEC_PRESERVES part, int value);
// BUS: typedef void (*Drop)(Bus *bus, Part *part, int value);
// BUS: void hit(Bus *WEAVEC_PRESERVES bus, Part *WEAVEC_PRESERVES part, int value);
// BUS: void cut(Bus *bus, Part *part, int value);
// MAIN: static void tell(Bus *WEAVEC_PRESERVES bus, Part *WEAVEC_PRESERVES part, int value)
// CHECK: main.c:{{[0-9]+}}:{{[0-9]+}}: error: 'p' and 'bus' overlap, and 'handler->drop' may change owners through argument 1
// CHECK: note: choice: declare it 'typedef void (*Drop)(Bus *WEAVEC_PRESERVES bus, Part *part, int value)', if each function that it is given releases nothing of it
// CHECK: main.c:{{[0-9]+}}:{{[0-9]+}}: error: 'p' was taken from 'bus' before the call to 'handler->drop'
//--- bus.h
#include <stdbool.h>
#include <stddef.h>
#include <weavec.h>
typedef struct Part { struct Part *WEAVEC_OWNED next; int id, hits; } Part;
typedef struct Bus { Part *WEAVEC_OWNED parts; int count; } Bus;
typedef void (*Visit)(Bus *bus, Part *part, int value);
typedef void (*Drop)(Bus *bus, Part *part, int value);
typedef struct { Visit visit; Drop drop; } Handler;
bool bus_add(Bus *bus, int id);
void bus_clear(Bus *WEAVEC_DROPS bus);
void hit(Bus *bus, Part *part, int value);
void grow(Bus *bus, Part *part, int value);
void cut(Bus *bus, Part *part, int value);
int walk(Bus *bus, const Handler *handler);
int drop(Bus *bus, const Handler *handler);
//--- bus.c
#include "bus.h"
#include <stdlib.h>
bool bus_add(Bus *bus, int id) {
  Part *p = calloc(1, sizeof *p);
  if (!p) return false;
  p->id = id;
  p->next = bus->parts;
  bus->parts = p;
  bus->count++;
  return true;
}
void bus_clear(Bus *WEAVEC_DROPS bus) {
  while (bus->parts) { Part *p = bus->parts; bus->parts = p->next; free(p); }
}
void hit(Bus *bus, Part *part, int value) { part->hits += value; bus->count += 0; }
void grow(Bus *bus, Part *part, int value) { if (part->id == value) bus_add(bus, 9); }
void cut(Bus *bus, Part *part, int value) {
  (void)value;
  Part *gone = part->next;
  if (!gone) return;
  part->next = gone->next;
  free(gone);
  bus->count--;
}
//--- main.c
#include "bus.h"
#include <stdio.h>
static void tell(Bus *bus, Part *part, int value) { printf("%d %d %d\n", bus->count, part->id, value); }
int walk(Bus *bus, const Handler *handler) {
  int hits = 0;
  for (Part *p = bus->parts; p; p = p->next) {
    handler->visit(bus, p, 2);
    hits += p->hits;
  }
  return hits;
}
int drop(Bus *bus, const Handler *handler) {
  int ids = 0;
  for (Part *p = bus->parts; p; p = p->next) {
    handler->drop(bus, p, 2);
    ids += p->id;
  }
  return ids;
}
int main(void) {
  Bus bus = {0};
  for (int i = 0; i < 4; i++) bus_add(&bus, i);
  static const Handler table[] = {{hit, tell}, {grow, cut}, {tell, tell}};
  int sum = 0;
  for (size_t i = 0; i < sizeof table / sizeof *table; i++)
    sum += walk(&bus, &table[i]);
  printf("%d %d\n", sum, bus.count);
  printf("%d\n", drop(&bus, &table[1]));
  bus_clear(&bus);
  return 0;
}
