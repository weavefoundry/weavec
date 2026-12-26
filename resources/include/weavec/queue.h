/*===- weavec/queue.h - Lists and queues with owners --------------*- C -*-===*\
|*
|* Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
|* See LICENSE for license information.
|* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
|*
|*===----------------------------------------------------------------------===*|
|*
|* The lists of BSD's <sys/queue.h>, by the same names, for safe C (RFC 0043
|* amendment 151). A list owns its nodes: the head owns the first, and each node
|* the next. Include this file in place of <sys/queue.h>.
|*
|*   struct job { int id; TAILQ_ENTRY(job) link; };
|*   TAILQ_HEAD(jobs, job) jobs = TAILQ_HEAD_INITIALIZER(jobs);
|*
|*   TAILQ_INSERT_TAIL(&jobs, job, link);
|*   while ((job = TAILQ_FIRST(&jobs)) != NULL) {
|*     TAILQ_REMOVE(&jobs, job, link);
|*     free(job);
|*   }
|*
|*   SLIST   linked one way: a stack.
|*   STAILQ  linked one way, with a tail: a queue. (SIMPLEQ is the same.)
|*   LIST    linked both ways: a node leaves with no list at hand.
|*   TAILQ   linked both ways, with a tail.
|*
|* An insertion gives the list the node, and a removal gives it back: what is
|* taken out is freed, returned or put in a list, or it is a leak that does not
|* compile. That the node was in the list is tested when the program runs.
|*
|* As with <sys/queue.h>, a macro may evaluate an argument more than once. A
|* node of a TAILQ has three pointers and not two.
|*
\*===----------------------------------------------------------------------===*/

#ifndef WEAVEC_QUEUE_H
#define WEAVEC_QUEUE_H

#include <stddef.h>
#include <weavec.h>

/* (A header that includes the system's after this one changes nothing.) */
#ifdef __has_include
#if __has_include(<sys/queue.h>)
#include <sys/queue.h>
#endif
#endif

/* clang-format off */
#undef SLIST_HEAD
#undef SLIST_HEAD_INITIALIZER
#undef SLIST_ENTRY
#undef SLIST_INIT
#undef SLIST_EMPTY
#undef SLIST_FIRST
#undef SLIST_NEXT
#undef SLIST_FOREACH
#undef SLIST_FOREACH_SAFE
#undef SLIST_INSERT_HEAD
#undef SLIST_INSERT_AFTER
#undef SLIST_REMOVE_HEAD
#undef SLIST_REMOVE_AFTER
#undef SLIST_REMOVE
#undef SLIST_FOREACH_FROM
#undef SLIST_FOREACH_FROM_SAFE
#undef SLIST_FOREACH_PREVPTR
#undef SLIST_END
#undef SLIST_CONCAT
#undef SLIST_SWAP
#undef SLIST_REMOVE_PREVPTR
#undef STAILQ_HEAD
#undef STAILQ_HEAD_INITIALIZER
#undef STAILQ_ENTRY
#undef STAILQ_INIT
#undef STAILQ_EMPTY
#undef STAILQ_FIRST
#undef STAILQ_LAST
#undef STAILQ_NEXT
#undef STAILQ_FOREACH
#undef STAILQ_FOREACH_SAFE
#undef STAILQ_INSERT_HEAD
#undef STAILQ_INSERT_TAIL
#undef STAILQ_INSERT_AFTER
#undef STAILQ_REMOVE_HEAD
#undef STAILQ_REMOVE_AFTER
#undef STAILQ_REMOVE
#undef STAILQ_CONCAT
#undef STAILQ_FOREACH_FROM
#undef STAILQ_FOREACH_FROM_SAFE
#undef STAILQ_SWAP
#undef SIMPLEQ_HEAD
#undef SIMPLEQ_HEAD_INITIALIZER
#undef SIMPLEQ_ENTRY
#undef SIMPLEQ_INIT
#undef SIMPLEQ_EMPTY
#undef SIMPLEQ_FIRST
#undef SIMPLEQ_NEXT
#undef SIMPLEQ_FOREACH
#undef SIMPLEQ_FOREACH_SAFE
#undef SIMPLEQ_INSERT_HEAD
#undef SIMPLEQ_INSERT_TAIL
#undef SIMPLEQ_INSERT_AFTER
#undef SIMPLEQ_REMOVE_HEAD
#undef SIMPLEQ_REMOVE_AFTER
#undef SIMPLEQ_REMOVE
#undef SIMPLEQ_CONCAT
#undef SIMPLEQ_LAST
#undef SIMPLEQ_END
#undef LIST_HEAD
#undef LIST_HEAD_INITIALIZER
#undef LIST_ENTRY
#undef LIST_INIT
#undef LIST_EMPTY
#undef LIST_FIRST
#undef LIST_NEXT
#undef LIST_FOREACH
#undef LIST_FOREACH_SAFE
#undef LIST_INSERT_HEAD
#undef LIST_INSERT_AFTER
#undef LIST_INSERT_BEFORE
#undef LIST_REMOVE
#undef LIST_FOREACH_FROM
#undef LIST_FOREACH_FROM_SAFE
#undef LIST_END
#undef LIST_PREV
#undef LIST_REPLACE
#undef LIST_CONCAT
#undef LIST_SWAP
#undef TAILQ_HEAD
#undef TAILQ_HEAD_INITIALIZER
#undef TAILQ_ENTRY
#undef TAILQ_INIT
#undef TAILQ_EMPTY
#undef TAILQ_FIRST
#undef TAILQ_LAST
#undef TAILQ_NEXT
#undef TAILQ_PREV
#undef TAILQ_FOREACH
#undef TAILQ_FOREACH_SAFE
#undef TAILQ_FOREACH_REVERSE
#undef TAILQ_FOREACH_REVERSE_SAFE
#undef TAILQ_INSERT_HEAD
#undef TAILQ_INSERT_TAIL
#undef TAILQ_INSERT_AFTER
#undef TAILQ_INSERT_BEFORE
#undef TAILQ_REMOVE
#undef TAILQ_CONCAT
#undef TAILQ_FOREACH_FROM
#undef TAILQ_FOREACH_FROM_SAFE
#undef TAILQ_FOREACH_REVERSE_FROM
#undef TAILQ_FOREACH_REVERSE_FROM_SAFE
#undef TAILQ_END
#undef TAILQ_REPLACE
#undef TAILQ_SWAP

/*===-- SLIST --------------------------------------------------------------===*/

#define SLIST_HEAD(name, type)                                                 \
  struct name {                                                                \
    struct type *WEAVEC_OWNED slh_first;                                       \
  }
#define SLIST_HEAD_INITIALIZER(head) {NULL}
#define SLIST_ENTRY(type)                                                      \
  struct {                                                                     \
    struct type *WEAVEC_OWNED sle_next;                                        \
  }

#define SLIST_INIT(head) ((void)((head)->slh_first = NULL))
#define SLIST_EMPTY(head) ((head)->slh_first == NULL)
#define SLIST_END(head) NULL
#define SLIST_FIRST(head) ((head)->slh_first)
#define SLIST_NEXT(elm, field) ((elm)->field.sle_next)
#define SLIST_FOREACH(var, head, field)                                        \
  for ((var) = (head)->slh_first; (var); (var) = (var)->field.sle_next)
#define SLIST_FOREACH_SAFE(var, head, field, next)                             \
  for ((var) = (head)->slh_first;                                              \
       (var) && ((next) = (var)->field.sle_next, 1); (var) = (next))

#define SLIST_INSERT_HEAD(head, elm, field)                                    \
  do {                                                                         \
    (elm)->field.sle_next = (head)->slh_first;                                 \
    (head)->slh_first = (elm);                                                 \
  } while (0)
#define SLIST_INSERT_AFTER(at, elm, field)                                     \
  do {                                                                         \
    (elm)->field.sle_next = (at)->field.sle_next;                              \
    (at)->field.sle_next = (elm);                                              \
  } while (0)
#define SLIST_REMOVE_HEAD(head, field)                                         \
  ((void)((head)->slh_first = (head)->slh_first->field.sle_next))
#define SLIST_REMOVE_AFTER(at, field)                                          \
  ((void)((at)->field.sle_next = (at)->field.sle_next->field.sle_next))
#define SLIST_REMOVE(head, elm, type, field)                                   \
  do {                                                                         \
    struct type *WEAVEC_OWNED *weavec_at_ = &(head)->slh_first;                \
    while (*weavec_at_ != (elm))                                               \
      weavec_at_ = &(*weavec_at_)->field.sle_next;                             \
    *weavec_at_ = (elm)->field.sle_next;                                       \
    (elm)->field.sle_next = NULL;                                              \
  } while (0)

/*===-- STAILQ -------------------------------------------------------------===*/

/* `stqh_last` is the address of the pointer that owns the next node. */
#define STAILQ_HEAD(name, type)                                                \
  struct name {                                                                \
    struct type *WEAVEC_OWNED stqh_first;                                      \
    struct type *WEAVEC_OWNED *stqh_last;                                      \
  }
#define STAILQ_HEAD_INITIALIZER(head) {NULL, &(head).stqh_first}
#define STAILQ_ENTRY(type)                                                     \
  struct {                                                                     \
    struct type *WEAVEC_OWNED stqe_next;                                       \
  }

#define STAILQ_INIT(head)                                                      \
  do {                                                                         \
    (head)->stqh_first = NULL;                                                 \
    (head)->stqh_last = &(head)->stqh_first;                                   \
  } while (0)
#define STAILQ_EMPTY(head) ((head)->stqh_first == NULL)
#define STAILQ_FIRST(head) ((head)->stqh_first)
#define STAILQ_LAST(head, type, field)                                         \
  ((head)->stqh_first == NULL                                                  \
       ? NULL                                                                  \
       : (struct type *)(void *)((char *)(head)->stqh_last -                   \
                                 offsetof(struct type, field.stqe_next)))
#define STAILQ_NEXT(elm, field) ((elm)->field.stqe_next)
#define STAILQ_FOREACH(var, head, field)                                       \
  for ((var) = (head)->stqh_first; (var); (var) = (var)->field.stqe_next)
#define STAILQ_FOREACH_SAFE(var, head, field, next)                            \
  for ((var) = (head)->stqh_first;                                             \
       (var) && ((next) = (var)->field.stqe_next, 1); (var) = (next))

#define STAILQ_INSERT_HEAD(head, elm, field)                                   \
  do {                                                                         \
    if ((head)->stqh_first == NULL)                                            \
      (head)->stqh_last = &(elm)->field.stqe_next;                             \
    (elm)->field.stqe_next = (head)->stqh_first;                               \
    (head)->stqh_first = (elm);                                                \
  } while (0)
#define STAILQ_INSERT_TAIL(head, elm, field)                                   \
  do {                                                                         \
    (elm)->field.stqe_next = NULL;                                             \
    *(head)->stqh_last = (elm);                                                \
    (head)->stqh_last = &(elm)->field.stqe_next;                               \
  } while (0)
#define STAILQ_INSERT_AFTER(head, at, elm, field)                              \
  do {                                                                         \
    if ((at)->field.stqe_next == NULL)                                         \
      (head)->stqh_last = &(elm)->field.stqe_next;                             \
    (elm)->field.stqe_next = (at)->field.stqe_next;                            \
    (at)->field.stqe_next = (elm);                                             \
  } while (0)
#define STAILQ_REMOVE_HEAD(head, field)                                        \
  do {                                                                         \
    (head)->stqh_first = (head)->stqh_first->field.stqe_next;                  \
    if ((head)->stqh_first == NULL)                                            \
      (head)->stqh_last = &(head)->stqh_first;                                 \
  } while (0)
#define STAILQ_REMOVE_AFTER(head, at, field)                                   \
  do {                                                                         \
    (at)->field.stqe_next = (at)->field.stqe_next->field.stqe_next;            \
    if ((at)->field.stqe_next == NULL)                                         \
      (head)->stqh_last = &(at)->field.stqe_next;                              \
  } while (0)
#define STAILQ_REMOVE(head, elm, type, field)                                  \
  do {                                                                         \
    struct type *WEAVEC_OWNED *weavec_at_ = &(head)->stqh_first;               \
    while (*weavec_at_ != (elm))                                               \
      weavec_at_ = &(*weavec_at_)->field.stqe_next;                            \
    if ((elm)->field.stqe_next == NULL)                                        \
      (head)->stqh_last = weavec_at_;                                          \
    *weavec_at_ = (elm)->field.stqe_next;                                      \
    (elm)->field.stqe_next = NULL;                                             \
  } while (0)
/* (With two arguments, or the type and the member too, as FreeBSD has it.) */
#define STAILQ_CONCAT(head, ...) WEAVEC_STAILQ_CONCAT_(head, __VA_ARGS__, )
#define WEAVEC_STAILQ_CONCAT_(head, other, ...)                                \
  do {                                                                         \
    if ((other)->stqh_first != NULL) {                                         \
      *(head)->stqh_last = (other)->stqh_first;                                \
      (other)->stqh_first = NULL;                                              \
      (head)->stqh_last = (other)->stqh_last;                                  \
      (other)->stqh_last = &(other)->stqh_first;                               \
    }                                                                          \
  } while (0)

#define SIMPLEQ_HEAD(name, type) STAILQ_HEAD(name, type)
#define SIMPLEQ_HEAD_INITIALIZER(head) STAILQ_HEAD_INITIALIZER(head)
#define SIMPLEQ_ENTRY(type) STAILQ_ENTRY(type)
#define SIMPLEQ_INIT(head) STAILQ_INIT(head)
#define SIMPLEQ_EMPTY(head) STAILQ_EMPTY(head)
#define SIMPLEQ_END(head) NULL
#define SIMPLEQ_FIRST(head) STAILQ_FIRST(head)
#define SIMPLEQ_NEXT(elm, field) STAILQ_NEXT(elm, field)
#define SIMPLEQ_FOREACH(var, head, field) STAILQ_FOREACH(var, head, field)
#define SIMPLEQ_FOREACH_SAFE(var, head, field, next)                           \
  STAILQ_FOREACH_SAFE(var, head, field, next)
#define SIMPLEQ_INSERT_HEAD(head, elm, field)                                  \
  STAILQ_INSERT_HEAD(head, elm, field)
#define SIMPLEQ_INSERT_TAIL(head, elm, field)                                  \
  STAILQ_INSERT_TAIL(head, elm, field)
#define SIMPLEQ_INSERT_AFTER(head, at, elm, field)                             \
  STAILQ_INSERT_AFTER(head, at, elm, field)
#define SIMPLEQ_REMOVE_HEAD(head, field) STAILQ_REMOVE_HEAD(head, field)
#define SIMPLEQ_REMOVE_AFTER(head, at, field)                                  \
  STAILQ_REMOVE_AFTER(head, at, field)
#define SIMPLEQ_REMOVE(head, elm, type, field)                                 \
  STAILQ_REMOVE(head, elm, type, field)
#define SIMPLEQ_CONCAT(head, other) STAILQ_CONCAT(head, other)

/*===-- LIST ---------------------------------------------------------------===*/

#define LIST_HEAD(name, type)                                                  \
  struct name {                                                                \
    struct type *WEAVEC_OWNED lh_first;                                        \
  }
#define LIST_HEAD_INITIALIZER(head) {NULL}
/* `le_prev` is the address of the pointer that owns the node. */
#define LIST_ENTRY(type)                                                       \
  struct {                                                                     \
    struct type *WEAVEC_OWNED le_next;                                         \
    struct type *WEAVEC_OWNED *le_prev;                                        \
  }

#define LIST_INIT(head) ((void)((head)->lh_first = NULL))
#define LIST_EMPTY(head) ((head)->lh_first == NULL)
#define LIST_END(head) NULL
#define LIST_FIRST(head) ((head)->lh_first)
#define LIST_NEXT(elm, field) ((elm)->field.le_next)
#define LIST_FOREACH(var, head, field)                                         \
  for ((var) = (head)->lh_first; (var); (var) = (var)->field.le_next)
#define LIST_FOREACH_SAFE(var, head, field, next)                              \
  for ((var) = (head)->lh_first;                                               \
       (var) && ((next) = (var)->field.le_next, 1); (var) = (next))

#define LIST_INSERT_HEAD(head, elm, field)                                     \
  do {                                                                         \
    if ((head)->lh_first != NULL)                                              \
      (head)->lh_first->field.le_prev = &(elm)->field.le_next;                 \
    (elm)->field.le_prev = &(head)->lh_first;                                  \
    (elm)->field.le_next = (head)->lh_first;                                   \
    (head)->lh_first = (elm);                                                  \
  } while (0)
#define LIST_INSERT_AFTER(at, elm, field)                                      \
  do {                                                                         \
    if ((at)->field.le_next != NULL)                                           \
      (at)->field.le_next->field.le_prev = &(elm)->field.le_next;              \
    (elm)->field.le_prev = &(at)->field.le_next;                               \
    (elm)->field.le_next = (at)->field.le_next;                                \
    (at)->field.le_next = (elm);                                               \
  } while (0)
#define LIST_INSERT_BEFORE(at, elm, field)                                     \
  do {                                                                         \
    (elm)->field.le_prev = (at)->field.le_prev;                                \
    (at)->field.le_prev = &(elm)->field.le_next;                               \
    (elm)->field.le_next = *(elm)->field.le_prev;                              \
    *(elm)->field.le_prev = (elm);                                             \
  } while (0)
#define LIST_REMOVE(elm, field)                                                \
  do {                                                                         \
    if ((elm)->field.le_next != NULL)                                          \
      (elm)->field.le_next->field.le_prev = (elm)->field.le_prev;              \
    *(elm)->field.le_prev = (elm)->field.le_next;                              \
    (elm)->field.le_next = NULL;                                               \
    (elm)->field.le_prev = NULL;                                               \
  } while (0)
/* `with` takes the place of `elm`, which leaves the list. */
#define LIST_REPLACE(elm, with, field)                                         \
  do {                                                                         \
    if ((elm)->field.le_next != NULL)                                          \
      (elm)->field.le_next->field.le_prev = &(with)->field.le_next;            \
    (with)->field.le_prev = (elm)->field.le_prev;                              \
    (with)->field.le_next = (elm)->field.le_next;                              \
    *(elm)->field.le_prev = (with);                                            \
    (elm)->field.le_next = NULL;                                               \
    (elm)->field.le_prev = NULL;                                               \
  } while (0)

/*===-- TAILQ --------------------------------------------------------------===*/

#define TAILQ_HEAD(name, type)                                                 \
  struct name {                                                                \
    struct type *WEAVEC_OWNED tqh_first;                                       \
    struct type *tqh_last;                                                     \
  }
#define TAILQ_HEAD_INITIALIZER(head) {NULL, NULL}
/* `tqe_at` is the address of the pointer that owns the node. */
#define TAILQ_ENTRY(type)                                                      \
  struct {                                                                     \
    struct type *WEAVEC_OWNED tqe_next;                                        \
    struct type *tqe_prev;                                                     \
    struct type *WEAVEC_OWNED *tqe_at;                                         \
  }

#define TAILQ_INIT(head)                                                       \
  do {                                                                         \
    (head)->tqh_first = NULL;                                                  \
    (head)->tqh_last = NULL;                                                   \
  } while (0)
#define TAILQ_EMPTY(head) ((head)->tqh_first == NULL)
#define TAILQ_END(head) NULL
#define TAILQ_FIRST(head) ((head)->tqh_first)
#define TAILQ_LAST(head, headname) ((head)->tqh_last)
#define TAILQ_NEXT(elm, field) ((elm)->field.tqe_next)
#define TAILQ_PREV(elm, headname, field) ((elm)->field.tqe_prev)
#define TAILQ_FOREACH(var, head, field)                                        \
  for ((var) = (head)->tqh_first; (var); (var) = (var)->field.tqe_next)
#define TAILQ_FOREACH_SAFE(var, head, field, next)                             \
  for ((var) = (head)->tqh_first;                                              \
       (var) && ((next) = (var)->field.tqe_next, 1); (var) = (next))
#define TAILQ_FOREACH_REVERSE(var, head, headname, field)                      \
  for ((var) = (head)->tqh_last; (var); (var) = (var)->field.tqe_prev)
#define TAILQ_FOREACH_REVERSE_SAFE(var, head, headname, field, previous)       \
  for ((var) = (head)->tqh_last;                                               \
       (var) && ((previous) = (var)->field.tqe_prev, 1); (var) = (previous))

#define TAILQ_INSERT_HEAD(head, elm, field)                                    \
  do {                                                                         \
    if ((head)->tqh_first != NULL) {                                           \
      (head)->tqh_first->field.tqe_prev = (elm);                               \
      (head)->tqh_first->field.tqe_at = &(elm)->field.tqe_next;                \
    } else {                                                                   \
      (head)->tqh_last = (elm);                                                \
    }                                                                          \
    (elm)->field.tqe_prev = NULL;                                              \
    (elm)->field.tqe_at = &(head)->tqh_first;                                  \
    (elm)->field.tqe_next = (head)->tqh_first;                                 \
    (head)->tqh_first = (elm);                                                 \
  } while (0)
#define TAILQ_INSERT_TAIL(head, elm, field)                                    \
  do {                                                                         \
    (elm)->field.tqe_next = NULL;                                              \
    (elm)->field.tqe_prev = (head)->tqh_last;                                  \
    if ((head)->tqh_first == NULL) {                                           \
      (elm)->field.tqe_at = &(head)->tqh_first;                                \
      (head)->tqh_first = (elm);                                               \
    } else {                                                                   \
      (elm)->field.tqe_at = &(head)->tqh_last->field.tqe_next;                 \
      (head)->tqh_last->field.tqe_next = (elm);                                \
    }                                                                          \
    (head)->tqh_last = (elm);                                                  \
  } while (0)
#define TAILQ_INSERT_AFTER(head, at, elm, field)                               \
  do {                                                                         \
    if ((at)->field.tqe_next != NULL) {                                        \
      (at)->field.tqe_next->field.tqe_prev = (elm);                            \
      (at)->field.tqe_next->field.tqe_at = &(elm)->field.tqe_next;             \
    } else {                                                                   \
      (head)->tqh_last = (elm);                                                \
    }                                                                          \
    (elm)->field.tqe_prev = (at);                                              \
    (elm)->field.tqe_at = &(at)->field.tqe_next;                               \
    (elm)->field.tqe_next = (at)->field.tqe_next;                              \
    (at)->field.tqe_next = (elm);                                              \
  } while (0)
#define TAILQ_INSERT_BEFORE(at, elm, field)                                    \
  do {                                                                         \
    (elm)->field.tqe_prev = (at)->field.tqe_prev;                              \
    (elm)->field.tqe_at = (at)->field.tqe_at;                                  \
    (at)->field.tqe_prev = (elm);                                              \
    (at)->field.tqe_at = &(elm)->field.tqe_next;                               \
    (elm)->field.tqe_next = *(elm)->field.tqe_at;                              \
    *(elm)->field.tqe_at = (elm);                                              \
  } while (0)
#define TAILQ_REMOVE(head, elm, field)                                         \
  do {                                                                         \
    if ((elm)->field.tqe_next != NULL) {                                       \
      (elm)->field.tqe_next->field.tqe_prev = (elm)->field.tqe_prev;           \
      (elm)->field.tqe_next->field.tqe_at = (elm)->field.tqe_at;               \
    } else {                                                                   \
      (head)->tqh_last = (elm)->field.tqe_prev;                                \
    }                                                                          \
    *(elm)->field.tqe_at = (elm)->field.tqe_next;                              \
    (elm)->field.tqe_next = NULL;                                              \
    (elm)->field.tqe_prev = NULL;                                              \
    (elm)->field.tqe_at = NULL;                                                \
  } while (0)
#define TAILQ_CONCAT(head, other, field)                                       \
  do {                                                                         \
    if ((other)->tqh_first != NULL) {                                          \
      (other)->tqh_first->field.tqe_prev = (head)->tqh_last;                   \
      if ((head)->tqh_first == NULL) {                                         \
        (other)->tqh_first->field.tqe_at = &(head)->tqh_first;                 \
        (head)->tqh_first = (other)->tqh_first;                                \
      } else {                                                                 \
        (other)->tqh_first->field.tqe_at = &(head)->tqh_last->field.tqe_next;  \
        (head)->tqh_last->field.tqe_next = (other)->tqh_first;                 \
      }                                                                        \
      (head)->tqh_last = (other)->tqh_last;                                    \
      (other)->tqh_first = NULL;                                               \
      (other)->tqh_last = NULL;                                                \
    }                                                                          \
  } while (0)
/* `with` takes the place of `elm`, which leaves the list. */
#define TAILQ_REPLACE(head, elm, with, field)                                  \
  do {                                                                         \
    if ((elm)->field.tqe_next != NULL) {                                       \
      (elm)->field.tqe_next->field.tqe_prev = (with);                          \
      (elm)->field.tqe_next->field.tqe_at = &(with)->field.tqe_next;           \
    } else {                                                                   \
      (head)->tqh_last = (with);                                               \
    }                                                                          \
    (with)->field.tqe_prev = (elm)->field.tqe_prev;                            \
    (with)->field.tqe_at = (elm)->field.tqe_at;                                \
    (with)->field.tqe_next = (elm)->field.tqe_next;                            \
    *(elm)->field.tqe_at = (with);                                             \
    (elm)->field.tqe_next = NULL;                                              \
    (elm)->field.tqe_prev = NULL;                                              \
    (elm)->field.tqe_at = NULL;                                                \
  } while (0)
/* clang-format on */

#endif /* WEAVEC_QUEUE_H */
