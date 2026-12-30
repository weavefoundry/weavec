// RFC 0043 amendment 228: nodes taken out of lists: with a node behind that is
// null at first or that always stays, with what the node owns released before
// it is unlinked, and through a cursor to the link.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

typedef struct Node {
  int v;
  char *WEAVEC_OWNED s;
  struct Node *WEAVEC_OWNED next;
} Node;

void c1_a(Node * WEAVEC_OWNED * head, Node *p, int k) {
  Node *a = p ? p->next : *head;
  if (!a)
    return;
  free(a->s);
  if (p)
    p->next = a->next;
  else
    *head = a->next;
  free(a);
}
void c2_a(Node * WEAVEC_OWNED * head, int k) {
  Node *p = NULL, *a = *head;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
  a->s = NULL;
  if (p)
    p->next = a->next;
  else
    *head = a->next;
  free(a);
}
void c3_a(Node * WEAVEC_OWNED * head, int k) {
  Node *p = NULL, *a = *head;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
  free(a->s);
  a->s = NULL;
  if (p) {
    p->next = a->next;
  } else {
    *head = a->next;
  }
  free(a);
}
void c4_a(Node * WEAVEC_OWNED * head, int k) {
  Node *p = NULL, *a = *head;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a || a->s)
    return;
  if (p)
    p->next = a->next;
  else
    *head = a->next;
  free(a);
}
void c5_a(Node * WEAVEC_OWNED * head, int k) {
  Node *p = NULL, *a = *head;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a || a->s)
    return;
  if (p) {
    p->next = a->next;
    free(a);
  } else {
    *head = a->next;
    free(a);
  }
}
void c1_b(Node * WEAVEC_OWNED * head, int k) {
  Node *p = NULL, *a = *head;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
  free(a->s);
  if (p) {
    p->next = a->next;
    free(a);
    return;
  }
  *head = a->next;
  free(a);
}
void c2_b(Node * WEAVEC_OWNED * head, int k) {
  Node *p = NULL, *a = *head;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
// expected-error@+1 {{'a->s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(a->s);
  if (p) {
    p->next = a->next;
    puts(a->s);
    free(a);
    return;
  }
  *head = a->next;
  free(a);
}
void c3_b(Node * WEAVEC_OWNED * head, int k) {
  Node *p = NULL, *a = *head;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
// expected-error@+1 {{'a->s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(a->s);
  if (p) {
    p->next = a->next;
    free(a);
    return;
  }
  if (k)
    return;
  *head = a->next;
  free(a);
}
void c4_b(Node * WEAVEC_OWNED * head, int k) {
  Node *p = NULL, *a = *head;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
// expected-error@+1 {{'a->s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(a->s);
  if (p) {
    if (p->s)
      puts(p->s);
    p->next = a->next;
    free(a);
    return;
  }
  *head = a->next;
  free(a);
}
void c5_b(Node * WEAVEC_OWNED * head, Node *q, int k) {
  Node *p = NULL, *a = *head;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
// expected-error@+1 {{'a->s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(a->s);
  if (p) {
    Node *z = *head;
    while (z) {
      if (z->s)
        puts(z->s);
      z = z->next;
    }
    p->next = a->next;
    free(a);
    return;
  }
  *head = a->next;
  free(a);
}
void c6_b(Node * WEAVEC_OWNED * head, int k) {
  Node *p = NULL, *a = *head;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
// expected-error@+1 {{'a->s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(a->s);
  if (p) {
    p->next = a->next;
    free(a);
  }
}
void c7_b(Node * WEAVEC_OWNED * head, int k) {
  Node *p = NULL, *a = *head;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
// expected-error@+1 {{'a->s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(a->s);
  if (p) {
    p->next = a->next;
    free(a);
  } else {
// expected-error@+1 {{'(*head)->s' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    (*head)->s = strdup("n");
  }
}
void c1_c(Node * WEAVEC_OWNED * head, int k) {
  Node *p = *head;
  if (!p)
    return;
  Node *a = p->next;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
  free(a->s);
  p->next = a->next;
  free(a);
}
void c2_c(Node *p, int k) {
  Node *a = p->next;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
  free(a->s);
  p->next = a->next;
  free(a);
}
void c3_c(Node *p, int k) {
  while (p->next && p->next->v != k)
    p = p->next;
  Node *a = p->next;
  if (!a)
    return;
  free(a->s);
  p->next = a->next;
  free(a);
}
void c4_c(Node * WEAVEC_OWNED * head, int k) {
  Node *p = *head;
  Node *a = p ? p->next : NULL;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
  free(a->s);
  p->next = a->next;
  free(a);
}
void c5_c(Node *l, int k) {
  for (Node *p = l, *a = l->next; a; p = a, a = a->next)
    if (a->v == k) {
      p->next = a->next;
      free(a->s);
      free(a);
      return;
    }
}
void c6_c(Node *l, int k) {
  Node *p = l, *a = l->next;
  while (a) {
    if (a->v == k) {
      p->next = a->next;
      free(a->s);
      free(a);
      a = p->next;
    } else {
      p = a;
      a = a->next;
    }
  }
}
void b1_d(Node *l, Node *m, int k) {
  Node *p = l, *a = p->next;
  p = m;
  if (!a)
    return;
  free(a->s);
  p->next = a->next;
// expected-error@+1 {{'a->s' may still own its block when 'a' is released [weavec-safe:owner-leak]}}
  free(a);
// expected-error@+1 {{'l->next->s' is left moved when 'b1_d' returns [weavec-safe:owner-moved]}}
}
void b3_d(Node *l, Node *m, int k) {
  Node *p = l, *a = p->next;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
  free(a->s);
  p->next = a->next;
  free(a);
// expected-error@+1 {{'a' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  p->v = a->v;
}
void b4_d(Node *l, int k) {
  Node *p = l, *a = p->next;
  if (!a)
    return;
  p->next = NULL;
  p = a;
// expected-error@+1 {{'a' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  a = a->next;
  if (!a)
    return;
  free(a->s);
// expected-error@+1 {{'p' points into what 'a' owned before it was replaced [weavec-safe:stale-borrow]}}
  p->next = a->next;
// expected-error@+1 {{'a' is given up while 'a->next' still owns its block [weavec-safe:owner-moved]}}
  free(a);
}
void b5_d(Node *l, int k) {
  Node *p = l, *a = p->next;
  while (a && a->v != k) {
    p = a;
    if (p->v)
      p = l;
    a = a->next;
  }
  if (!a)
    return;
  free(a->s);
  p->next = a->next;
// expected-error@+1 {{'a' is given up while 'p->next' still owns its block [weavec-safe:owner-moved]}}
  free(a);
}
void b7_d(Node *l, int k) {
  Node *p = l, *a = p->next;
  while (a) {
    if (a->v == k) {
      p->next = a->next;
      free(a->s);
      free(a);
    }
// expected-error@+1 {{'a' is used after it was moved [weavec-safe:owner-moved]}}
    p = a;
    a = a->next;
  }
}
void b8_d(Node *l, int k) {
  Node *p = l, *a = p->next;
  if (!a)
    return;
  p->next = a->next;
  a->next = NULL;
// expected-error@+1 {{'l->next' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  p->next = a->next;
  free(a->s);
  free(a);
}
void b9_d(Node *l, int k) {
  Node *p = l, *a = p->next;
  if (!a)
    return;
  Node *q = a->next;
  p->next = q;
  free(a->s);
  free(a);
}
void c2_d(Node *l, int k) {
  Node *p = l, *a = p->next;
  while (a) {
    Node *n = a->next;
    if (a->v == k) {
      p->next = n;
      free(a->s);
      free(a);
    } else
      p = a;
    a = n;
  }
}
void d1_d(Node *l, int k) {
  Node *a = l->next, *p = l;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
  p->next = a->next;
  free(a->s);
  free(a);
}
void d2_d(Node *l, int k) {
  Node *p, *a;
  p = l;
  a = l->next;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
  p->next = a->next;
  free(a->s);
  free(a);
}
void d3_d(Node *l, Node *m, int k) {
  Node *a = l->next, *p = m;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
  p->next = a->next;
  free(a->s);
// expected-error@+1 {{'a' is given up while 'l->next' still owns its block [weavec-safe:owner-moved]}}
  free(a);
}
void d4_d(Node *l, Node *m, int k) {
  Node *p = l;
  l = m;
  Node *a = l->next;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
  p->next = a->next;
  free(a->s);
// expected-error@+1 {{'a' is given up while 'l->next' still owns its block [weavec-safe:owner-moved]}}
  free(a);
}
void d5_d(Node *l, Node *m, int k) {
  Node *a = l->next;
  l = m;
  Node *p = l;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
  p->next = a->next;
  free(a->s);
// expected-error@+1 {{'a' is given up while 'l->next' still owns its block [weavec-safe:owner-moved]}}
  free(a);
}
void b1_e(Node * WEAVEC_OWNED * head) {
  Node *WEAVEC_OWNED *p = head;
  while (*p) {
    Node *n = *p;
    p = &n->next;
  }
  Node *m = *head;
  if (!m)
    return;
  *head = m->next;
  free(m->s);
  free(m);
// expected-error@+1 {{'p' points into what 'm' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  *p = NULL;
}
void b2_e(Node * WEAVEC_OWNED * head) {
  Node *WEAVEC_OWNED *p = head;
  if (*p) {
    Node *n = *p;
    p = &n->next;
  }
  Node *m = *head;
  if (!m)
    return;
  *head = m->next;
  free(m->s);
  free(m);
// expected-error@+1 {{'p' points into what 'm' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  *p = NULL;
}
void b3_e(Node * WEAVEC_OWNED * head, Node *WEAVEC_OWNED x) {
  Node *WEAVEC_OWNED *p = head;
  Node *n = *p;
  if (n) {
    p = &n->next;
    n = *head;
    *head = n->next;
    free(n->s);
    free(n);
  }
// expected-error@+1 {{'p' points into what 'n' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  *p = x;
}
void b4_e(Node * WEAVEC_OWNED * head) {
  Node *WEAVEC_OWNED *p = head;
  Node *n;
// expected-error@+4 {{'p' points into what 'n->next' owned before it was moved into '*head' [weavec-safe:stale-borrow]}}
// expected-error@+3 {{'*p' may be '*head', which may have been moved into 'n' [weavec-safe:owner-moved]}}
// expected-error@+2 {{'*p' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'n' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  while ((n = *p)) {
    p = &n->next;
    if (n->v) {
      *head = n->next;
      free(n->s);
      free(n);
    }
  }
}
void b5_e(Node * WEAVEC_OWNED * head) {
  Node *WEAVEC_OWNED *p = head;
  Node *n = *p;
  if (!n)
    return;
  p = &n->next;
  n = *head;
  *head = n->next;
  n->next = NULL;
  Node *q = *p;
  free(n->s);
  free(n);
  if (q)
// expected-error@+1 {{'q' points into what 'n' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    puts(q->s);
// expected-error@+1 {{'p' points into what 'n' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  *p = NULL;
}
void b6_e(Node * WEAVEC_OWNED * head) {
  Node *n = *head;
  if (!n)
    return;
  int *v = &n->v;
  n = n->next;
  if (!n)
    return;
  Node *f = *head;
  *head = f->next;
  free(f->s);
  free(f);
// expected-error@+1 {{'v' points into what 'f' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  printf("%d", *v);
}
void a1_e(Node * WEAVEC_OWNED * head, int k) {
  Node *WEAVEC_OWNED *p = head;
  Node *n;
  while ((n = *p)) {
    if (n->v == k) {
      *p = n->next;
      n->next = NULL;
      free(n->s);
      free(n);
    } else
      p = &n->next;
  }
}
void a2_e(Node * WEAVEC_OWNED * head, Node *WEAVEC_OWNED x) {
  Node *WEAVEC_OWNED *p = head;
  while (*p) {
    Node *n = *p;
    if (n->v > x->v)
      break;
    p = &n->next;
  }
  x->next = *p;
  *p = x;
}
void c3_f(Node * WEAVEC_OWNED * head, int k) {
  Node *p = *head, *a = p ? p->next : NULL;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
  free(a->s);
  p->next = a->next;
  free(a);
}
void c4_f(Node * WEAVEC_OWNED * head, int k) {
  Node *p = NULL, *a = *head;
  while (a && a->v != k) {
    p = a;
    a = a->next;
  }
  if (!a)
    return;
  if (p) {
    free(a->s);
    p->next = a->next;
    free(a);
  } else {
    free(a->s);
    *head = a->next;
    free(a);
  }
}
