// A message that was stored in a topic is no part of a subscriber that leaves
// it (RFC 0043, amendment 365).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct message {
  struct message *WEAVEC_OWNED next;
  unsigned long id;
} message;
typedef struct subscriber {
  struct subscriber *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
  unsigned long seen;
} subscriber;
typedef struct topic {
  message *WEAVEC_OWNED first, *WEAVEC_OWNED *last;
  subscriber *WEAVEC_OWNED subs;
} topic;
int looks(const message *m);
static void sub_free(subscriber *WEAVEC_OWNED s) {
  free(s->name);
  free(s);
}
unsigned long p1(topic *WEAVEC_ESCAPES t) {
  message *m = calloc(1, sizeof *m);
  if (!m)
    return 0;
  *t->last = m;
  t->last = &m->next;
  for (subscriber **at = &t->subs; *at;) {
    subscriber *s = *at;
    if (looks(m)) {
      *at = s->next;
      sub_free(s);
      continue;
    }
    s->seen = m->id;
    at = &s->next;
  }
  return m->id;
}
unsigned long p2(topic *WEAVEC_ESCAPES t) {
  message *m = calloc(1, sizeof *m);
  if (!m)
    return 0;
  *t->last = m;
  t->last = &m->next;
  subscriber *s = t->subs;
  if (s) {
    t->subs = s->next;
    sub_free(s);
  }
  return m->id;
}
unsigned long p3(topic *WEAVEC_ESCAPES t) {
  message *m = calloc(1, sizeof *m);
  if (!m)
    return 0;
  *t->last = m;
  t->last = &m->next;
  for (subscriber **at = &t->subs; *at; at = &(*at)->next)
    if (looks(m)) {
      subscriber *s = *at;
      *at = s->next;
      sub_free(s);
      break;
    }
  return m->id;
}
unsigned long p4(topic *t, message *m) {
  for (subscriber **at = &t->subs; *at;) {
    subscriber *s = *at;
    if (looks(m)) {
      *at = s->next;
      sub_free(s);
      continue;
    }
    s->seen = m->id;
    at = &s->next;
  }
  return m->id;
}
unsigned long p5(topic *t) {
  message *m = t->first;
  if (!m)
    return 0;
  for (subscriber **at = &t->subs; *at;) {
    subscriber *s = *at;
    if (looks(m)) {
      *at = s->next;
      sub_free(s);
      continue;
    }
    s->seen = m->id;
    at = &s->next;
  }
  return m->id;
}
unsigned long p6(topic *WEAVEC_ESCAPES t) {
  message *m = calloc(1, sizeof *m);
  if (!m)
    return 0;
  *t->last = m;
  t->last = &m->next;
  for (subscriber **at = &t->subs; *at;) {
    subscriber *s = *at;
    if (looks(m)) {
      *at = s->next;
      free(s->name);
      free(s);
      continue;
    }
    s->seen = m->id;
    at = &s->next;
  }
  return m->id;
}
unsigned long p7(topic *t) {
  message *m = calloc(1, sizeof *m);
  if (!m)
    return 0;
  m->next = t->first;
  t->first = m;
  for (subscriber **at = &t->subs; *at;) {
    subscriber *s = *at;
    if (looks(m)) {
      *at = s->next;
      free(s->name);
      free(s);
      continue;
    }
    s->seen = m->id;
    at = &s->next;
  }
  return m->id;
}
/* A name may be in any subscriber. */
char p8(topic *t) {
  const char *name = t->subs ? t->subs->name : NULL;
  if (!name)
    return 0;
  subscriber *s = t->subs;
  t->subs = s->next;
  sub_free(s);
// expected-error@+1 {{'name' points into what 's' owned before it was moved to 'sub_free' [weavec-safe:stale-borrow]}}
  return name[0];
}
char p9(topic *t) {
  subscriber *second = t->subs ? t->subs->next : NULL;
  if (!second)
    return 0;
  subscriber *s = t->subs;
  t->subs = s->next;
  sub_free(s);
  return second->name[0];
}
