// A store of topics in a hash table of `void *` values, in several files:
// what the table takes and keeps, and what its iterator is of (RFC 0061,
// amendment 102).
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/hash.c %t/main.c %t/store.c %t/topic.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/hash.h --check-prefix=HASH_H
// RUN: %weavec_cc -O1 -fno-weavec %t/hash.c %t/main.c %t/store.c %t/topic.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/hash.c %t/main.c %t/store.c %t/topic.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}echo: first{{$}}
// OUT-NEXT: {{^}}echo: second{{$}}
// OUT-NEXT: {{^}}echo: third{{$}}
// OUT-NEXT: {{^}}echo: fourth{{$}}
// OUT-NEXT: {{^}}echo: fifth{{$}}
// OUT-NEXT: {{^}}gone -1{{$}}
// OUT-NEXT: {{^}}4 22{{$}}
// OUT-NEXT: {{^}}logs (1): 1=start{{$}}
// OUT-NEXT: {{^}}news (3): 3=third 4=fourth 5=fifth [echo 5]{{$}}
// OUT-NEXT: {{^}}0 -1{{$}}
// OUT-NEXT: {{^}}journal (1): 1=start{{$}}
// OUT-NEXT: {{^}}news (3): 3=third 4=fourth 5=fifth [echo 5]{{$}}
// OUT-NEXT: {{^}}t00 (1): 1=t00{{$}}
// OUT-NEXT: {{^}}t02 (0):{{$}}
// OUT-NEXT: {{^}}t04 (0):{{$}}
// OUT-NEXT: {{^}}t06 (1): 1=t06{{$}}
// OUT-NEXT: {{^}}t08 (0):{{$}}
// OUT-NEXT: {{^}}t10 (0):{{$}}
// HASH_H: bool hash_set(hash *h, const char *key, void *WEAVEC_ESCAPES WEAVEC_OWNED_IF(return) value);
// HASH_H: hash_iter hash_begin(const hash *h WEAVEC_LIFETIMEBOUND);
//--- hash.h
#ifndef HASH_H
#define HASH_H
#include <stdbool.h>
#include <stddef.h>
typedef void (*hash_free_fn)(void *value);
typedef struct hash hash;
typedef struct hash_iter {
  const hash *of;
  size_t slot;
  const char *key;
  void *value;
} hash_iter;
hash *hash_new(hash_free_fn release);
void hash_free(hash *h);
bool hash_set(hash *h, const char *key, void *value);
void *hash_get(const hash *h, const char *key);
void *hash_take(hash *h, const char *key);
size_t hash_count(const hash *h);
hash_iter hash_begin(const hash *h);
bool hash_next(hash_iter *it);
#endif
//--- store.h
#ifndef STORE_H
#define STORE_H
#include "hash.h"
#include "topic.h"
typedef struct store store;
store *store_new(void);
void store_free(store *s);
topic *store_topic(store *s, const char *name);
int store_drop(store *s, const char *name);
int store_rename(store *s, const char *from, const char *to);
void store_list(const store *s);
#endif
//--- topic.h
#ifndef TOPIC_H
#define TOPIC_H
#include <stddef.h>
typedef struct message {
  struct message *next;
  unsigned long id;
  size_t size;
  char body[];
} message;
typedef int (*deliver_fn)(void *ctx, const message *m);
typedef struct subscriber {
  struct subscriber *next;
  char *name;
  deliver_fn deliver;
  void *ctx;
  unsigned long seen;
} subscriber;
typedef struct topic {
  char *name;
  message *first, **last;
  size_t count, limit;
  unsigned long next_id;
  subscriber *subs;
} topic;
topic *topic_new(const char *name, size_t limit);
void topic_free(topic *t);
unsigned long topic_publish(topic *t, const char *text);
int topic_subscribe(topic *t, const char *name, deliver_fn deliver, void *ctx);
int topic_unsubscribe(topic *t, const char *name);
#endif
//--- hash.c
#include "hash.h"
#include <stdlib.h>
#include <string.h>
typedef struct slot {
  char *key;
  void *value;
} slot;
struct hash {
  slot *slots;
  size_t cap, count;
  hash_free_fn release;
};
static size_t hash_of(const char *key) {
  size_t h = 5381;
  while (*key)
    h = h * 33 + (unsigned char)*key++;
  return h;
}
static size_t find(const slot *slots, size_t cap, const char *key) {
  size_t i = hash_of(key) & (cap - 1);
  while (slots[i].key && strcmp(slots[i].key, key) != 0)
    i = (i + 1) & (cap - 1);
  return i;
}
hash *hash_new(hash_free_fn release) {
  hash *h = calloc(1, sizeof *h);
  if (!h)
    return NULL;
  h->cap = 8;
  h->slots = calloc(h->cap, sizeof *h->slots);
  if (!h->slots) {
    free(h);
    return NULL;
  }
  h->release = release;
  return h;
}
void hash_free(hash *h) {
  if (!h)
    return;
  for (size_t i = 0; i < h->cap; i++) {
    free(h->slots[i].key);
    if (h->slots[i].value && h->release)
      h->release(h->slots[i].value);
  }
  free(h->slots);
  free(h);
}
static bool grow(hash *h) {
  size_t cap = h->cap * 2;
  slot *slots = calloc(cap, sizeof *slots);
  if (!slots)
    return false;
  for (size_t i = 0; i < h->cap; i++)
    if (h->slots[i].key)
      slots[find(slots, cap, h->slots[i].key)] = h->slots[i];
  free(h->slots);
  h->slots = slots;
  h->cap = cap;
  return true;
}
bool hash_set(hash *h, const char *key, void *value) {
  if ((h->count + 1) * 4 > h->cap * 3 && !grow(h))
    return false;
  slot *s = &h->slots[find(h->slots, h->cap, key)];
  if (s->key) {
    if (h->release)
      h->release(s->value);
    s->value = value;
    return true;
  }
  if (!(s->key = strdup(key)))
    return false;
  s->value = value;
  h->count++;
  return true;
}
void *hash_get(const hash *h, const char *key) {
  return h->slots[find(h->slots, h->cap, key)].value;
}
void *hash_take(hash *h, const char *key) {
  size_t i = find(h->slots, h->cap, key);
  if (!h->slots[i].key)
    return NULL;
  void *value = h->slots[i].value;
  free(h->slots[i].key);
  h->slots[i] = (slot){0};
  h->count--;
  for (size_t j = (i + 1) & (h->cap - 1); h->slots[j].key;
       j = (j + 1) & (h->cap - 1)) {
    slot moved = h->slots[j];
    h->slots[j] = (slot){0};
    h->slots[find(h->slots, h->cap, moved.key)] = moved;
  }
  return value;
}
size_t hash_count(const hash *h) { return h->count; }
hash_iter hash_begin(const hash *h) { return (hash_iter){.of = h}; }
bool hash_next(hash_iter *it) {
  while (it->slot < it->of->cap) {
    const slot *s = &it->of->slots[it->slot++];
    if (s->key) {
      it->key = s->key;
      it->value = s->value;
      return true;
    }
  }
  return false;
}
//--- main.c
#include "store.h"
#include <stdio.h>
#include <string.h>
struct tally {
  int count, limit;
  size_t bytes;
};
static int count(void *ctx, const message *m) {
  struct tally *t = ctx;
  t->bytes += m->size;
  return ++t->count >= t->limit ? -1 : 0;
}
static int echo(void *ctx, const message *m) {
  printf("%s: %s\n", (const char *)ctx, m->body);
  return 0;
}
int main(void) {
  store *s = store_new();
  if (!s)
    return 1;
  struct tally t = {.limit = 4};
  char prefix[] = "echo";
  topic *news = store_topic(s, "news");
  topic *logs = store_topic(s, "logs");
  if (news && logs) {
    topic_publish(news, "first");
    topic_subscribe(news, "tally", count, &t);
    topic_subscribe(news, "echo", echo, prefix);
    topic_publish(news, "second");
    topic_publish(news, "third");
    topic_publish(news, "fourth");
    topic_publish(news, "fifth");
    topic_publish(logs, "start");
    printf("gone %d\n", topic_unsubscribe(news, "tally"));
  }
  printf("%d %zu\n", t.count, t.bytes);
  store_list(s);
  printf("%d", store_rename(s, "logs", "journal"));
  printf(" %d\n", store_rename(s, "logs", "x"));
  for (int i = 0; i < 12; i++) {
    char name[16];
    snprintf(name, sizeof name, "t%02d", i);
    topic *each = store_topic(s, name);
    if (each && i % 3 == 0)
      topic_publish(each, name);
    if (i % 2)
      store_drop(s, name);
  }
  store_list(s);
  store_free(s);
  return 0;
}
//--- store.c
#include "store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct store {
  hash *topics;
  size_t limit;
};
static void release_topic(void *value) { topic_free(value); }
store *store_new(void) {
  store *s = malloc(sizeof *s);
  if (s) {
    s->limit = 3;
    s->topics = hash_new(release_topic);
    if (!s->topics) {
      free(s);
      s = NULL;
    }
  }
  return s;
}
void store_free(store *s) {
  if (s)
    hash_free(s->topics);
  free(s);
}
topic *store_topic(store *s, const char *name) {
  topic *t = hash_get(s->topics, name);
  if (!t) {
    t = topic_new(name, s->limit);
    if (t && !hash_set(s->topics, name, t)) {
      topic_free(t);
      return NULL;
    }
  }
  return t;
}
int store_drop(store *s, const char *name) {
  topic *t = hash_take(s->topics, name);
  if (!t)
    return -1;
  topic_free(t);
  return 0;
}
int store_rename(store *s, const char *from, const char *to) {
  topic *t = hash_take(s->topics, from);
  if (!t)
    return -1;
  char *name = strdup(to);
  if (name) {
    free(t->name);
    t->name = name;
  }
  if (!hash_set(s->topics, to, t)) {
    topic_free(t);
    return -1;
  }
  return 0;
}
static int by_name(const void *a, const void *b) {
  const topic *const *x = a, *const *y = b;
  return strcmp((*x)->name, (*y)->name);
}
void store_list(const store *s) {
  size_t n = hash_count(s->topics), i = 0;
  const topic **all = calloc(n ? n : 1, sizeof *all);
  if (!all)
    return;
  hash_iter it = hash_begin(s->topics);
  while (i < n && hash_next(&it))
    all[i++] = it.value;
  qsort(all, i, sizeof *all, by_name);
  for (size_t j = 0; j < i; j++) {
    printf("%s (%zu):", all[j]->name, all[j]->count);
    for (const message *m = all[j]->first; m; m = m->next)
      printf(" %lu=%s", m->id, m->body);
    for (const subscriber *sub = all[j]->subs; sub; sub = sub->next)
      printf(" [%s %lu]", sub->name, sub->seen);
    putchar('\n');
  }
  free(all);
}
//--- topic.c
#include "topic.h"
#include <stdlib.h>
#include <string.h>
topic *topic_new(const char *name, size_t limit) {
  topic *t = calloc(1, sizeof *t);
  if (!t)
    return NULL;
  t->name = strdup(name);
  if (!t->name) {
    free(t);
    return NULL;
  }
  t->last = &t->first;
  t->limit = limit;
  t->next_id = 1;
  return t;
}
static void sub_free(subscriber *s) {
  free(s->name);
  free(s);
}
void topic_free(topic *t) {
  if (!t)
    return;
  for (message *m = t->first, *next; m; m = next) {
    next = m->next;
    free(m);
  }
  while (t->subs) {
    subscriber *s = t->subs;
    t->subs = s->next;
    sub_free(s);
  }
  free(t->name);
  free(t);
}
static void trim(topic *t) {
  while (t->count > t->limit) {
    message *old = t->first;
    t->first = old->next;
    if (!t->first)
      t->last = &t->first;
    free(old);
    t->count--;
  }
}
unsigned long topic_publish(topic *t, const char *text) {
  size_t size = strlen(text);
  message *m = malloc(sizeof *m + size + 1);
  if (!m)
    return 0;
  m->next = NULL;
  m->id = t->next_id++;
  m->size = size;
  memcpy(m->body, text, size + 1);
  *t->last = m;
  t->last = &m->next;
  t->count++;
  for (subscriber **at = &t->subs; *at;) {
    subscriber *s = *at;
    if (s->deliver(s->ctx, m) < 0) {
      *at = s->next;
      sub_free(s);
      continue;
    }
    s->seen = m->id;
    at = &s->next;
  }
  unsigned long id = m->id;
  trim(t);
  return id;
}
int topic_subscribe(topic *t, const char *name, deliver_fn deliver, void *ctx) {
  subscriber *s = calloc(1, sizeof *s);
  if (!s || !(s->name = strdup(name))) {
    free(s);
    return -1;
  }
  s->deliver = deliver;
  s->ctx = ctx;
  s->next = t->subs;
  t->subs = s;
  int sent = 0;
  for (const message *m = t->first; m; m = m->next, sent++)
    if (deliver(ctx, m) < 0)
      break;
  return sent;
}
int topic_unsubscribe(topic *t, const char *name) {
  for (subscriber **at = &t->subs; *at; at = &(*at)->next)
    if (strcmp((*at)->name, name) == 0) {
      subscriber *gone = *at;
      *at = gone->next;
      sub_free(gone);
      return 0;
    }
  return -1;
}
