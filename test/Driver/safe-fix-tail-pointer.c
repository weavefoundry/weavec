// RFC 0061 amendment 97: what a pointer to a link points to is an owner,
// whoever else holds the same blocks (a timer's message).
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/mailbox.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/mailbox.c --check-prefix=MAILBOX_C
// RUN: %weavec_cc -O1 -fno-weavec %t/mailbox.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/mailbox.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}12345{{$}}
// MAILBOX_C: struct message *WEAVEC_OWNED next;
// MAILBOX_C: struct message *WEAVEC_OWNED head, *WEAVEC_OWNED *tail;
// MAILBOX_C: static void message_free(struct message *WEAVEC_OWNED m)
//--- mailbox.c
#include <stdio.h>
#include <stdlib.h>

struct message {
  int value;
  struct message *next;
};

struct actor {
  int dead;
  struct message *head, **tail;
};

static struct actor *actor_new(void) {
  struct actor *a = calloc(1, sizeof *a);
  if (!a)
    abort();
  a->tail = &a->head;
  return a;
}

static void message_free(struct message *m) { free(m); }

struct timer {
  int due;
  struct message *m;
};

struct timers {
  struct timer at[4];
  int count;
};

static struct message *message_new(int value) {
  struct message *m = calloc(1, sizeof *m);
  if (!m)
    abort();
  m->value = value;
  return m;
}

static void post_later(struct timers *ts, int due, struct message *m) {
  if (ts->count == 4)
    abort();
  struct timer t = {.due = due, .m = m};
  ts->at[ts->count++] = t;
}

static struct timer pop_timer(struct timers *ts) {
  struct timer last = ts->at[--ts->count];
  return last;
}

static void post(struct actor *a, struct message *m) {
  m->next = NULL;
  if (a->dead) {
    message_free(m);
    return;
  }
  *a->tail = m;
  a->tail = &m->next;
}

static int take(struct actor *a, int *value) {
  struct message *m = a->head;
  if (!m)
    return 0;
  a->head = m->next;
  if (!a->head)
    a->tail = &a->head;
  *value = m->value;
  message_free(m);
  return 1;
}

int main(void) {
  struct actor *a = actor_new();
  struct timers timers = {0};
  int sum = 0, value;
  for (int i = 1; i <= 4; ++i)
    post(a, message_new(i));
  while (take(a, &value))
    sum = sum * 10 + value;
  post_later(&timers, 7, message_new(5));
  struct timer t = pop_timer(&timers);
  post(a, t.m);
  a->dead = 1;
  post(a, message_new(6));
  while (take(a, &value))
    sum = sum * 10 + value;
  printf("%d\n", sum);
  free(a);
  return 0;
}
