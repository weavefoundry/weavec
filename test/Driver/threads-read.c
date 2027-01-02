// RFC 0067 amendment 31: threads may read what a pointer to `const` leads to,
// plain pointers below it included, as long as no thread changes an object of
// one of those types.
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -c main.c -o main.o
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -c sum.c -o sum.o
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -c count.c -o count.o
// RUN: %weavec_cc main.o sum.o -pthread -o good
// RUN: ./good | FileCheck main.c
// RUN: not %weavec_cc main.o count.o -pthread -o bad 2>&1 | FileCheck --match-full-lines count.c
// RUN: not %weavec_cc -std=gnu17 -O1 -fweavec-safe main.c cast.c -pthread -o cast 2>&1 | FileCheck cast.c
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -shared -fPIC hidden.c text.c -pthread -o read.so
// RUN: not %weavec_cc -std=gnu17 -O1 -fweavec-safe -DCHANGE=1 -shared -fPIC hidden.c text.c -pthread -o bad.so 2>&1 | FileCheck --check-prefix=CHECK1 text.c
// RUN: not %weavec_cc -std=gnu17 -O1 -fweavec-safe -DCHANGE=2 -shared -fPIC hidden.c text.c -pthread -o bad.so 2>&1 | FileCheck --check-prefix=CHECK2 text.c
// RUN: not %weavec_cc -std=gnu17 -O1 -fweavec-safe -DCHANGE=3 -shared -fPIC hidden.c text.c -pthread -o bad.so 2>&1 | FileCheck --check-prefix=CHECK3 text.c
// RUN: not %weavec_cc -std=gnu17 -O1 -fweavec-safe -DCHANGE=4 -shared -fPIC hidden.c text.c -pthread -o bad.so 2>&1 | FileCheck --check-prefix=CHECK4 text.c

//--- graph.h
#include <weavec.h>
struct node {
  struct node *WEAVEC_OWNED next;
  struct node *to; // another node of the list
  long value;
  long seen;
};
struct graph {
  struct node *WEAVEC_OWNED first;
  struct node *last;
};
long visit(const struct graph *graph);

//--- main.c
#include "graph.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
struct part {
  const struct graph *graph;
  long total;
};
static void *run(void *arg) {
  struct part *part = arg;
  part->total = visit(part->graph);
  return NULL;
}
int main(void) {
  struct graph graph = {0};
  for (int i = 0; i < 5; i++) {
    struct node *node = calloc(1, sizeof *node);
    if (!node)
      abort();
    node->value = i;
    node->to = graph.first ? graph.first : NULL;
    node->next = graph.first;
    graph.first = node;
  }
  struct part parts[2];
  pthread_t threads[2];
  for (int i = 0; i < 2; i++) {
    parts[i] = (struct part){.graph = &graph};
    if (pthread_create(&threads[i], NULL, run, &parts[i]) != 0)
      abort();
  }
  for (int i = 0; i < 2; i++)
    pthread_join(threads[i], NULL);
  printf("%ld\n", parts[0].total + parts[1].total); // CHECK: 32
  while (graph.first) {
    struct node *next = graph.first->next;
    free(graph.first);
    graph.first = next;
  }
}

//--- sum.c
#include "graph.h"
long visit(const struct graph *graph) {
  long total = 0;
  for (const struct node *node = graph->first; node; node = node->next)
    total += node->value + (node->to ? node->to->value : 0);
  return total;
}

//--- count.c
#include "graph.h"
static void see(struct node *node) {
  node->seen++;
}
long visit(const struct graph *graph) {
  long total = 0;
  for (const struct node *node = graph->first; node; node = node->next) {
    total += node->value;
    if (node->to)
      see(node->to);
  }
  return total;
}
// CHECK: count.o: error: a thread may change an object of type 'node' that others read, with no lock [weavec-safe:thread-share]
// CHECK-NEXT: count.c:3:9: note: it is changed here, in 'see', which a thread runs
// CHECK-NEXT: main.c:29:48: note: what threads are given here leads to one, through a pointer to 'const' and then one that is not: make that a pointer to 'const' too, or guard the object with a lock

//--- cast.c
#include "graph.h"
long visit(const struct graph *graph) {
  struct graph *mine = (struct graph *)graph;
  mine->last = 0;
  return 0;
}
// CHECK: error: a thread may change an object of type 'graph' that others read
// CHECK-NEXT: cast.c:3:24: note: it is changed here, in 'visit'

//--- text.h
#include <weavec.h>
struct table; // only text.c knows it
struct names {
  struct table *table;
  void *any;
  char *first;
  char **rest;
};
long look(const struct names *names);
struct table *WEAVEC_OWNED make_table(void);

//--- hidden.c
// Members that lead to numbers, to a `void *`, and to a struct that the file
// only names.
#include "text.h"
#include <pthread.h>
#include <stdlib.h>
struct part {
  const struct names *names;
};
static void *run(void *arg) {
  struct part *part = arg;
  look(part->names);
  return NULL;
}
void start(const struct names *WEAVEC_ESCAPES names) {
  struct part a = {.names = names};
  struct part b = {.names = names};
  pthread_t one, two;
  if (pthread_create(&one, NULL, run, &a) != 0)
    abort();
  if (pthread_create(&two, NULL, run, &b) != 0)
    abort();
  pthread_join(one, NULL);
  pthread_join(two, NULL);
}

//--- text.c
#include "text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct entry {
  int uses;
};
struct table {
  struct entry *WEAVEC_OWNED entry;
  int size;
};
struct table *WEAVEC_OWNED make_table(void) {
  return calloc(1, sizeof(struct table));
}
static int size_of(const struct table *table) {
  return table->size;
}
#ifndef CHANGE
long look(const struct names *names) {
  printf("%s %d\n", names->first, names->first[0]);
  if (!names->any || !names->table)
    return 0;
  return (long)strlen(names->rest[0]) + *names->rest[1] +
         size_of(names->table);
}
#elif CHANGE == 1
long look(const struct names *names) {
  names->rest[0][1] = 'x';
  return 0;
}
#elif CHANGE == 2
long look(const struct names *names) {
  int *number = names->any;
  return ++*number;
}
#elif CHANGE == 3
static void count(struct entry *entry) {
  entry->uses++;
}
long look(const struct names *names) {
  if (names->table->entry)
    count(names->table->entry);
  return 0;
}
#else
long look(const struct names *names) {
  memset(names->first, 0, 2);
  return 0;
}
#endif
// CHECK1: error: a thread may change what 'rest' of 'names' points to, which others read, with no lock [weavec-safe:thread-share]
// CHECK1-NEXT: text.c:28:10: note: it is used here through a pointer that may change it, in 'look', which a thread runs: only read it, through a pointer to 'const'
// CHECK2: error: a thread may change what 'any' of 'names' points to, which others read
// CHECK3: error: a thread may change an object of type 'entry' that others read, with no lock
// CHECK3-NEXT: text.c:38:10: note: it is changed here, in 'count', which a thread runs
// CHECK3-NEXT: hidden.c:18:39: note: what threads are given here leads to one
// CHECK4: error: a thread may change what 'first' of 'names' points to, which others read
