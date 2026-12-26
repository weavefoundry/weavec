// RFC 0061 amendment 3: a function that returns with an owner in a local, or with a
// parameter that it takes, is given the statement that releases it, with the
// program's own function where one takes that type.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// RUN: %weavec_cc -O2 -fweavec-safe %t/f.c -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// RUN: %weavec_cc -O2 %s -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// OUT: {{^}}3 98 2 1 1 5 x 5{{$}}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *next;
  char *name;
};
struct list {
  char *items[2];
  int count;
};
struct request {
  char *path, *body;
};

// Every call in this file gives a node whose `next` was moved out: the program
// compares it with null here (amendment 117 of RFC 0043).
// CHECK-LABEL: void node_free(
void node_free(struct node *n) {
  free(n->name);
  // CHECK-NOT: {{^}}  if (n->next)
  // CHECK: {{^}}  free(n);
  free(n);
}
static struct node *node_new(const char *name, struct node *next) {
  struct node *n = malloc(sizeof *n);
  if (!n)
    abort();
  n->name = strdup(name);
  n->next = next;
  return n;
}
static void request_free(struct request *r) {
  free(r->path);
  free(r->body);
  r->path = r->body = NULL;
}

// CHECK-LABEL: static int push(
static int push(struct list *l, char *text) {
  // CHECK: {{^}}    { free(text); return -1; }
  if (l->count == 2)
    return -1;
  l->items[l->count++] = text;
  return 0;
}

// CHECK-LABEL: static int measure(
static int measure(const char *text, int kind) {
  char *copy = strdup(text);
  if (!copy)
    return 0;
  // CHECK: {{^}}    { free(copy); return kind; }
  if (kind > 2)
    return kind;
  switch (kind) {
  // What is returned is read before the block is gone.
  // CHECK: {{^}}    { int result = copy[1]; free(copy); return result; }
  case 1:
    return copy[1];
  default:
    break;
  }
  // CHECK: {{^}}  int result = (int)strlen(copy); free(copy); return result;
  return (int)strlen(copy);
}

// CHECK-LABEL: static int ask(
static int ask(int fail) {
  struct request r = {0};
  r.path = strdup("/");
  r.body = strdup("body");
  // CHECK: {{^}}    request_free(&r);
  // CHECK-NEXT: {{^}}    return 1;
  if (fail) {
    return 1;
  }
  request_free(&r);
  return 0;
}

// CHECK-LABEL: static void show(
static void show(int count) {
  for (int i = 0; i < count; i++) {
    char *text = strdup("x");
    if (text)
      printf("%s", text);
    // CHECK: {{^}}    free(text);
    // CHECK-NEXT: {{^}}  }
  }
}

// CHECK-LABEL: static int again(
static int again(void) {
  char *text = strdup("one");
  // CHECK: {{^}}  free(text);
  // CHECK-NEXT: {{^}}  text = strdup("three");
  text = strdup("three");
  if (!text)
    abort();
  int length = (int)strlen(text);
  free(text);
  return length;
}

// Not where something may still need the block: a counter says when it does, a
// place keeps it, and a function of another file may keep it.
// RUN: not %weavec check --limit=0 %s -- -DCHOICES 2>&1 | FileCheck %s --check-prefix=CHOICE
#ifdef CHOICES
struct shared {
  int references;
};
void put(struct shared *WEAVEC_OWNED s) {
  if (--s->references == 0)
    free(s);
}
// CHOICE: [[@LINE-1]]:1: error: returning while 's' may still own its block
// CHOICE-NOT: write 'free(s);'
static struct shared *last;
void remember(struct shared *WEAVEC_ESCAPES s) { last = s; }
void other(const struct shared *s);
void keep(void) {
  struct shared *WEAVEC_OWNED s = calloc(1, sizeof *s);
  remember(s);
  // CHOICE: [[@LINE+2]]:1: error: 's' goes out of scope while it may still own its block
  // CHOICE: note: choice: write 'if (s) put(s);' at the end
}
void give(void) {
  struct shared *WEAVEC_OWNED s = calloc(1, sizeof *s);
  other(s);
  // CHOICE: [[@LINE+2]]:1: error: 's' goes out of scope while it may still own its block
  // CHOICE: note: choice: write 'if (s) put(s);' at the end
}
void renew(int again) {
  char *text = strdup("a");
  if (!text)
    abort();
  const char *first = text;
  // CHOICE: [[@LINE+3]]:5: error: 'text' is assigned over while it may still own its block
  // CHOICE: note: choice: write 'free(text);' before this
  if (again)
    text = strdup("b");
  printf("%c", *first);
  free(text);
}
#endif

int main(void) {
  printf("%d ", measure("abc", 3));
  printf("%d ", measure("abc", 1));
  printf("%d ", measure("ab", 0));
  printf("%d ", ask(1));
  struct list l = {0};
  int failed = 0;
  for (int i = 0; i < 3; i++) {
    char *text = strdup("item");
    if (!text)
      abort();
    failed += push(&l, text) != 0;
  }
  printf("%d ", failed);
  for (int i = 0; i < l.count; i++) {
    free(l.items[i]);
    l.items[i] = NULL;
  }
  struct node *WEAVEC_OWNED all = node_new("a", node_new("b", NULL));
  int length = 0;
  while (all) {
    struct node *WEAVEC_OWNED next = all->next;
    length += (int)strlen(all->name) + 1;
    all->next = NULL;
    node_free(all);
    all = next;
  }
  printf("%d ", length + 1);
  show(1);
  printf(" %d\n", again());
  return 0;
}
