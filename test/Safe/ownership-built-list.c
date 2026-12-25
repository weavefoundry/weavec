// RFC 0043 amendment 108: a list built in a loop. The assignment to its head
// runs the first time round alone, when the head owns nothing; and amendment
// 107: a node is used after a function linked it below the last one, which is
// null, or a reference, then.
//
// RUN: not %weavec_cc -fsyntax-only %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:
#include <stddef.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct node {
  struct node *WEAVEC_OWNED next;
  struct node *prev;
  struct node *WEAVEC_OWNED child;
  double value;
};
struct list {
  struct node *WEAVEC_OWNED head;
  struct node *tail;
  int count;
};
extern struct node *WEAVEC_OWNED node_new(double value);
extern void nodes_free(struct node *WEAVEC_OWNED n);
extern void list_reset(struct list *l);

struct node *WEAVEC_OWNED by_index(const double *v, size_t count) {
  struct node *head = NULL, *tail = NULL;
  for (size_t i = 0; i < count; i++) {
    struct node *n = node_new(v[i]);
    if (!n)
      break;
    if (i == 0)
      head = n;
    else
      tail->next = n;
    tail = n;
  }
  return head;
}
struct node *WEAVEC_OWNED by_last(const double *v, size_t count) {
  struct node *head = NULL, *tail = NULL;
  size_t i = 0;
  while (i < count) {
    struct node *n = node_new(v[i++]);
    if (!n)
      break;
    if (tail != NULL)
      tail->next = n;
    else
      head = n;
    tail = n;
  }
  return head;
}
struct list by_flag(const double *v, size_t count) {
  struct list l = {0};
  int first = 1;
  for (size_t i = 0; i < count; i++) {
    struct node *n = node_new(v[i]);
    if (!n)
      break;
    if (first) {
      l.head = n;
      first = 0;
    } else {
      l.tail->next = n;
    }
    l.tail = n;
    l.count++;
  }
  return l;
}
struct list by_count(const double *v, size_t count) {
  struct list l = {0};
  for (size_t i = 0; i < count; i++) {
    struct node *n = node_new(v[i]);
    if (!n)
      break;
    if (!l.count)
      l.head = n;
    else
      l.tail->next = n;
    l.tail = n;
    l.count++;
  }
  return l;
}
// The links through a function, and an array that owns the list on failure.
static void suffix(struct node *WEAVEC_ESCAPES last,
                   struct node *WEAVEC_OWNED n) {
  last->next = n;
  n->prev = last;
}
struct node *WEAVEC_OWNED numbers(const double *v, int count) {
  struct node *a = node_new(0), *n = NULL, *last = NULL;
  for (int i = 0; a && i < count; i++) {
    n = node_new(v[i]);
    if (!n) {
      nodes_free(a);
      return NULL;
    }
    if (!i)
      a->child = n;
    else
      suffix(last, n);
    last = n;
  }
  if (a && a->child)
    a->child->prev = n;
  return a;
}

// Where the head may be assigned twice, it may leak.
struct node *WEAVEC_OWNED sometimes(const double *v, size_t count) {
  struct node *head = NULL, *tail = NULL;
  for (size_t i = 0; i < count; i++) {
    struct node *n = node_new(v[i]);
    if (!n)
      break;
    if (!tail)
      // CHECK: :[[#@LINE+1]]:7: error: 'head' is assigned over while it may still own its block [weavec-safe:owner-leak]
      head = n;
    else
      tail->next = n;
    tail = n;
    if (v[i] < 0)
      tail = NULL;
  }
  return head;
}
struct node *WEAVEC_OWNED again(const double *v, size_t count) {
  struct node *head = NULL, *tail = NULL;
  for (int i = 0; count--; i++) {
    struct node *n = node_new(v[count]);
    if (!n)
      break;
    if (i == 0)
      // CHECK: :[[#@LINE+1]]:7: error: 'head' is assigned over while it may still own its block [weavec-safe:owner-leak]
      head = n;
    else
      tail->next = n;
    tail = n;
    if (v[count] < 0)
      i = -1;
  }
  return head;
}
struct node *WEAVEC_OWNED small(const double *v, size_t count) {
  struct node *head = NULL, *tail = NULL;
  for (unsigned char i = 0; count--; i++) {
    struct node *n = node_new(v[count]);
    if (!n)
      break;
    if (i == 0)
      // CHECK: :[[#@LINE+1]]:7: error: 'head' is assigned over while it may still own its block [weavec-safe:owner-leak]
      head = n;
    else
      tail->next = n;
    tail = n;
  }
  return head;
}
struct node *WEAVEC_OWNED in_turns(const double *v, size_t count, int turns) {
  struct node *head = NULL, *tail = NULL;
  while (turns--) {
    for (size_t i = 0; i < count; i++) {
      struct node *n = node_new(v[i]);
      if (!n)
        break;
      if (i == 0)
        // CHECK: :[[#@LINE+1]]:9: error: 'head' is assigned over while it may still own its block [weavec-safe:owner-leak]
        head = n;
      else
        tail->next = n;
      tail = n;
    }
  }
  return head;
}
struct list emptied(const double *v, size_t count) {
  struct list l = {0};
  for (size_t i = 0; i < count; i++) {
    struct node *n = node_new(v[i]);
    if (!n)
      break;
    if (!l.count)
      // CHECK: :[[#@LINE+1]]:9: error: 'l.head' is assigned over while it may still own its block [weavec-safe:owner-leak]
      l.head = n;
    else
      l.tail->next = n;
    l.tail = n;
    l.count++;
    list_reset(&l);
  }
  return l;
}
struct list renamed(const double *v, size_t count) {
  struct list l = {0};
  struct list *p = &l;
  for (size_t i = 0; i < count; i++) {
    struct node *n = node_new(v[i]);
    if (!n)
      break;
    if (!l.count)
      // CHECK: :[[#@LINE+1]]:9: error: 'l.head' is assigned over while it may still own its block [weavec-safe:owner-leak]
      l.head = n;
    else
      l.tail->next = n;
    l.tail = n;
    l.count++;
    p->count = 0;
  }
  return l;
}
