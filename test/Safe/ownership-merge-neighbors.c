// RFC 0043 amendments 323 and 324: nodes of a list that are merged, or given
// away, while a cursor and the node before it walk the list. Neither of the
// two is in the node that goes.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct N {
  int key, degree;
  struct N *parent;
  struct N *WEAVEC_OWNED child;
  struct N *WEAVEC_OWNED sibling;
} N;
static void link_trees(N *WEAVEC_OWNED child, N *WEAVEC_ESCAPES parent) {
  child->parent = parent;
  child->sibling = parent->child;
  parent->child = child;
  parent->degree++;
}
void take(N *WEAVEC_OWNED n);
int use(const N *n);
/* Accepted. */
N *WEAVEC_OWNED last_below_next(N *WEAVEC_OWNED head) {
  N *cur = head;
  N *next = cur->sibling;
  if (!next)
    return head;
  head = next;
  link_trees(cur, next);
  return head;
}
N *WEAVEC_OWNED merge_into_next(N *WEAVEC_OWNED head) {
  N *prev = NULL, *cur = head;
  if (!cur)
    return NULL;
  N *next = cur->sibling;
  while (next) {
    if (cur->degree != next->degree) {
      prev = cur;
      cur = next;
    } else {
      if (prev)
        prev->sibling = next;
      else
        head = next;
      link_trees(cur, next);
      cur = next;
    }
    next = cur->sibling;
  }
  return head;
}
N *WEAVEC_OWNED merge_all(N *WEAVEC_OWNED head) {
  N *cur = head;
  if (!cur)
    return NULL;
  N *next = cur->sibling;
  while (next) {
    cur->sibling = next->sibling;
    link_trees(next, cur);
    next = cur->sibling;
  }
  return head;
}
N *WEAVEC_OWNED consolidate(N *WEAVEC_OWNED head) {
  N *prev = NULL, *cur = head;
  if (!cur)
    return NULL;
  N *next = cur->sibling;
  while (next) {
    if (cur->degree != next->degree) {
      prev = cur;
      cur = next;
    } else if (cur->key <= next->key) {
      cur->sibling = next->sibling;
      link_trees(next, cur);
    } else {
      if (prev)
        prev->sibling = next;
      else
        head = next;
      link_trees(cur, next);
      cur = next;
    }
    next = cur->sibling;
  }
  return head;
}
N *WEAVEC_OWNED lowest(N *WEAVEC_OWNED head) {
  N *cur = head;
  if (!cur)
    return NULL;
  N *next = cur->sibling;
  while (next) {
    if (cur->key <= next->key) {
      cur->sibling = next->sibling;
      link_trees(next, cur);
    } else {
      head = next;
      link_trees(cur, next);
      cur = next;
    }
    next = cur->sibling;
  }
  return head;
}
void lowest_at(N * WEAVEC_OWNED * WEAVEC_ESCAPES at) {
  N *cur = *at;
  if (!cur)
    return;
  N *next = cur->sibling;
  while (next) {
    if (cur->key <= next->key) {
      cur->sibling = next->sibling;
      link_trees(next, cur);
    } else {
      *at = next;
      link_trees(cur, next);
      cur = next;
    }
    next = cur->sibling;
  }
}
N *WEAVEC_OWNED drop_equal(N *WEAVEC_OWNED head) {
  N *prev = NULL, *cur = head;
  if (!cur)
    return NULL;
  N *next = cur->sibling;
  while (next) {
    if (cur->degree != next->degree) {
      prev = cur;
      cur = next;
    } else {
      cur->sibling = next->sibling;
      next->sibling = NULL;
      take(next);
    }
    next = cur->sibling;
    if (prev && prev->sibling != cur)
      cur->key++;
  }
  return head;
}
N *WEAVEC_OWNED drop_equal_inside(N *WEAVEC_OWNED head) {
  N *prev = NULL, *cur = head;
  while (cur) {
    N *next = cur->sibling;
    if (next && cur->degree == next->degree) {
      cur->sibling = next->sibling;
      next->sibling = NULL;
      take(next);
    } else {
      prev = cur;
      cur = next;
    }
    if (prev)
      prev->key++;
  }
  return head;
}
void drop_borrowed(N *head) {
  N *prev = NULL;
  for (N *cur = head; cur;) {
    N *next = cur->sibling;
    if (!next)
      break;
    if (cur->degree == next->degree) {
      cur->sibling = next->sibling;
      next->sibling = NULL;
      take(next);
    } else {
      prev = cur;
      cur = next;
    }
  }
  if (prev)
    prev->key++;
}
void drop_from_first(N *head) {
  N *prev = head;
  N *cur = head;
  while (cur) {
    N *next = cur->sibling;
    if (!next)
      break;
    if (cur->degree == next->degree) {
      cur->sibling = next->sibling;
      next->sibling = NULL;
      take(next);
    } else {
      prev = cur;
      cur = next;
    }
  }
  prev->key++;
}
void drop_after_first(N *head) {
  N *prev = head;
  N *cur = prev->sibling;
  while (cur) {
    N *next = cur->sibling;
    if (!next)
      break;
    if (cur->degree == next->degree) {
      cur->sibling = next->sibling;
      next->sibling = NULL;
      take(next);
    } else {
      prev = cur;
      cur = next;
    }
  }
  prev->key++;
}
/* Errors: pointers to nodes that went with another. */
int other_list(N *WEAVEC_OWNED head, N *other) {
  N *cur = head, *next = cur->sibling;
  N *x = next ? next->child : NULL;
  next = other;
  take(head);
// expected-error@+1 {{'x' points into what 'head' owned before it was moved to 'take' [weavec-safe:stale-borrow]}}
  return x ? use(x) : use(next);
}
N *WEAVEC_OWNED cursor_is_gone(N *WEAVEC_OWNED head) {
  N *prev = NULL, *cur = head;
  if (!cur)
    return NULL;
  N *next = cur->sibling;
  while (next) {
    if (cur->degree != next->degree) {
      prev = cur;
      cur = next;
    } else if (cur->key <= next->key) {
      cur->sibling = next->sibling;
      link_trees(next, cur);
    } else {
      if (prev)
// expected-error@+1 {{'next' is given up while 'cur->sibling' still owns its block [weavec-safe:owner-moved]}}
        prev->sibling = next;
      else
// expected-error@+1 {{'next' is given up while 'cur->sibling' still owns its block [weavec-safe:owner-moved]}}
        head = next;
// expected-error@+3 {{'cur' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
// expected-error@+2 {{'next' points into what 'head' owned before it was replaced [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'cur' is moved to 'link_trees' (argument 1), and 'next' (argument 2) may point into it [weavec-safe:owner-moved]}}
      link_trees(cur, next);
    }
    next = cur->sibling;
  }
  return head;
}
N *WEAVEC_OWNED prev_is_gone(N *WEAVEC_OWNED head) {
  N *prev = NULL, *cur = head;
  if (!cur)
    return NULL;
  N *next = cur->sibling;
  while (next) {
    if (cur->degree != next->degree) {
      prev = cur;
      cur = next;
    } else if (cur->key <= next->key) {
      cur->sibling = next->sibling;
      link_trees(next, cur);
      prev = next;
    } else {
      if (prev)
// expected-error@+1 {{'next' is given up while 'cur->sibling' still owns its block [weavec-safe:owner-moved]}}
        prev->sibling = next;
      else
// expected-error@+1 {{'next' is given up while 'cur->sibling' still owns its block [weavec-safe:owner-moved]}}
        head = next;
// expected-error@+3 {{'cur' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
// expected-error@+2 {{'next' points into what 'head' owned before it was replaced [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'cur' is moved to 'link_trees' (argument 1), and 'next' (argument 2) may point into it [weavec-safe:owner-moved]}}
      link_trees(cur, next);
      cur = next;
    }
    next = cur->sibling;
  }
  return head;
}
N *WEAVEC_OWNED used_after_take(N *WEAVEC_OWNED head) {
  N *prev = NULL, *cur = head;
  if (!cur)
    return NULL;
  N *next = cur->sibling;
  while (next) {
    if (cur->degree != next->degree) {
      prev = cur;
      cur = next;
    } else if (cur->key <= next->key) {
      cur->sibling = next->sibling;
// expected-error@+1 {{'next' is moved to 'take' while 'next->sibling' was moved out of it and not assigned [weavec-safe:owner-moved]}}
      take(next);
// expected-error@+1 {{'next' is used after it was moved to 'take' [weavec-safe:owner-moved]}}
      cur->key = next->key;
    } else {
      if (prev)
// expected-error@+1 {{'prev' points into what 'next' owned before it was moved to 'take' [weavec-safe:stale-borrow]}}
        prev->sibling = next;
      else
        head = next;
// expected-error@+1 {{'cur' is moved to 'take' while 'cur->sibling' was moved out of it and not assigned [weavec-safe:owner-moved]}}
      take(cur);
      cur = next;
    }
    next = cur->sibling;
  }
  return head;
}
N *WEAVEC_OWNED child_of_taken(N *WEAVEC_OWNED head) {
  N *prev = NULL, *cur = head;
  if (!cur)
    return NULL;
  N *next = cur->sibling;
  while (next) {
    if (cur->degree != next->degree) {
      prev = cur;
      cur = next;
    } else {
      N *below = next->child;
      cur->sibling = next->sibling;
// expected-error@+1 {{'next' is moved to 'take' while 'next->sibling' was moved out of it and not assigned [weavec-safe:owner-moved]}}
      take(next);
      if (below)
// expected-error@+1 {{'below' points into what 'next' owned before it was moved to 'take' [weavec-safe:stale-borrow]}}
        cur->key = below->key;
    }
    next = cur->sibling;
    if (prev && prev->sibling != cur)
      cur->key++;
  }
  return head;
}
void prev_was_given(N *head) {
  N *prev = head, *cur = head;
  while (cur) {
    N *next = cur->sibling;
    if (!next)
      break;
    if (cur->degree == next->degree) {
      cur->sibling = next->sibling;
      next->sibling = NULL;
      prev = next;
      take(next);
    } else {
      prev = cur;
      cur = next;
    }
  }
// expected-error@+1 {{'prev' points into what 'next' owned before it was moved to 'take' [weavec-safe:stale-borrow]}}
  prev->key++;
}
void child_was_given(N *head) {
  N *cur = head, *child = NULL;
  while (cur) {
    N *next = cur->sibling;
    if (!next)
      break;
    child = next->child;
    if (cur->degree == next->degree) {
      cur->sibling = next->sibling;
      next->sibling = NULL;
      take(next);
    } else
      cur = next;
  }
  if (child)
// expected-error@+1 {{'child' points into what 'next' owned before it was moved to 'take' [weavec-safe:stale-borrow]}}
    child->key++;
}
