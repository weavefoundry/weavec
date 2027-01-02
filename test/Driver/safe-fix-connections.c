// Connections that go back to their pool, which closes the oldest at the
// end of its list, and the questions that hold one each (RFC 0043,
// amendment 368).
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/main.c %t/pool.c %t/session.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/pool.h --check-prefix=POOL_H
// RUN: FileCheck %s --input-file=%t/session.c --check-prefix=SESSION_C
// RUN: FileCheck %s --input-file=%t/session.h --check-prefix=SESSION_H
// RUN: %weavec_cc -O1 -fno-weavec %t/main.c %t/pool.c %t/session.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/main.c %t/pool.c %t/session.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}1 0 idle, 4 opened{{$}}
// OUT-NEXT: {{^}}cancel 1 0, 1 idle{{$}}
// OUT-NEXT: {{^}}ran 3, 2 idle, sum 15{{$}}
// OUT-NEXT: {{^}}1 1 ran 2, 2 idle, 5 opened{{$}}
// OUT-NEXT: {{^}}1: TIME@one#1/1{{$}}
// OUT-NEXT: {{^}}4: FREE@three#4/1{{$}}
// OUT-NEXT: {{^}}5: MORE@two#5/1{{$}}
// OUT-NEXT: {{^}}6: AGAIN@one#3/2{{$}}
// POOL_H: conn *WEAVEC_OWNED pool_get(pool *WEAVEC_ESCAPES p, const char *host);
// POOL_H-NEXT: void conn_close(conn *WEAVEC_OWNED c);
// SESSION_H: session *WEAVEC_OWNED session_new(pool *WEAVEC_ESCAPES p);
// SESSION_C: conn *WEAVEC_OWNED on;
//--- pool.h
#ifndef POOL_H
#define POOL_H
#include <stddef.h>
typedef struct pool pool;
typedef struct conn {
  int id, uses;
  char *host;
  struct pool *owner;
  struct conn *next;
} conn;
pool *pool_new(size_t limit);
void pool_free(pool *p);
conn *pool_get(pool *p, const char *host);
void conn_close(conn *c); /* gives it back to its pool */
size_t pool_idle(const pool *p);
int pool_opened(const pool *p);
#endif
//--- session.h
#ifndef SESSION_H
#define SESSION_H
#include "pool.h"
#include <stdbool.h>
typedef void (*done_fn)(void *context, int id, const char *answer);
typedef struct session session;
session *session_new(pool *p);
bool session_ask(session *s, const char *host, const char *question,
                 done_fn done, void *context);
bool session_cancel(session *s, int id);
size_t session_run(session *s);
void session_free(session *s);
#endif
//--- main.c
#include "session.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct log {
  char **lines;
  size_t n, cap;
  int failed;
} log;
static void add(void *context, int id, const char *answer) {
  log *l = context;
  if (l->n == l->cap) {
    size_t cap = l->cap ? 2 * l->cap : 4;
    char **lines = realloc(l->lines, cap * sizeof *lines);
    if (!lines) {
      l->failed++;
      return;
    }
    l->lines = lines;
    l->cap = cap;
  }
  size_t size = strlen(answer) + 16;
  char *line = malloc(size);
  if (!line) {
    l->failed++;
    return;
  }
  snprintf(line, size, "%d: %s", id, answer);
  l->lines[l->n++] = line;
}
static void count(void *context, int id, const char *answer) {
  int *sum = context;
  *sum += id + (int)strlen(answer);
}
int main(void) {
  pool *p = pool_new(2);
  session *s = p ? session_new(p) : NULL;
  log l = {0};
  int sum = 0;
  if (!s) {
    pool_free(p);
    return 1;
  }
  bool ok = session_ask(s, "one", "time", add, &l) &&
            session_ask(s, "two", "date", add, &l) &&
            session_ask(s, "one", "load", count, &sum) &&
            session_ask(s, "three", "free", add, &l);
  printf("%d %zu idle, %d opened\n", ok, pool_idle(p), pool_opened(p));
  bool gone = session_cancel(s, 2), again = session_cancel(s, 2);
  printf("cancel %d %d, %zu idle\n", gone, again, pool_idle(p));
  size_t first = session_run(s);
  printf("ran %zu, %zu idle, sum %d\n", first, pool_idle(p), sum);
  ok = session_ask(s, "two", "more", add, &l) &&
       session_ask(s, "one", "again", add, &l) &&
       session_ask(s, "three", "left", add, &l);
  gone = session_cancel(s, 7);
  size_t ran = session_run(s);
  printf("%d %d ran %zu, %zu idle, %d opened\n", ok, gone, ran, pool_idle(p),
         pool_opened(p));
  session_ask(s, "late", "never", add, &l);
  session_free(s);
  pool_free(p);
  for (size_t i = 0; i < l.n; i++) {
    puts(l.lines[i]);
    free(l.lines[i]);
  }
  free(l.lines);
  return l.failed;
}
//--- pool.c
#include "pool.h"
#include <stdlib.h>
#include <string.h>
struct pool {
  conn *idle;
  size_t nidle, limit;
  int opened;
};
pool *pool_new(size_t limit) {
  pool *p = calloc(1, sizeof *p);
  if (p)
    p->limit = limit;
  return p;
}
static void conn_free(conn *c) {
  free(c->host);
  free(c);
}
void pool_free(pool *p) {
  if (!p)
    return;
  while (p->idle) {
    conn *c = p->idle;
    p->idle = c->next;
    conn_free(c);
  }
  free(p);
}
conn *pool_get(pool *p, const char *host) {
  for (conn **at = &p->idle; *at; at = &(*at)->next) {
    conn *c = *at;
    if (strcmp(c->host, host) == 0) {
      *at = c->next;
      c->next = NULL;
      p->nidle--;
      c->uses++;
      return c;
    }
  }
  conn *c = calloc(1, sizeof *c);
  if (!c)
    return NULL;
  c->host = strdup(host);
  if (!c->host) {
    free(c);
    return NULL;
  }
  c->id = ++p->opened;
  c->uses = 1;
  c->owner = p;
  return c;
}
void conn_close(conn *c) {
  if (!c)
    return;
  pool *p = c->owner;
  if (p->nidle == p->limit) {
    /* the oldest goes */
    conn **at = &p->idle;
    while (*at && (*at)->next)
      at = &(*at)->next;
    if (*at) {
      conn_free(*at);
      *at = NULL;
      p->nidle--;
    }
  }
  c->next = p->idle;
  p->idle = c;
  p->nidle++;
}
size_t pool_idle(const pool *p) { return p->nidle; }
int pool_opened(const pool *p) { return p->opened; }
//--- session.c
#include "session.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct ask {
  int id;
  conn *on;
  char *question;
  done_fn done;
  void *context;
  struct ask *next;
} ask;
struct session {
  pool *conns;
  ask *first, **last;
  int last_id;
};
session *session_new(pool *p) {
  session *s = malloc(sizeof *s);
  if (!s)
    return NULL;
  *s = (session){.conns = p};
  s->last = &s->first;
  return s;
}
static void ask_free(ask *a) {
  conn_close(a->on);
  free(a->question);
  free(a);
}
bool session_ask(session *s, const char *host, const char *question,
                 done_fn done, void *context) {
  ask *a = calloc(1, sizeof *a);
  if (!a)
    return false;
  a->question = strdup(question);
  a->on = pool_get(s->conns, host);
  if (!a->question || !a->on) {
    ask_free(a);
    return false;
  }
  a->id = ++s->last_id;
  a->done = done;
  a->context = context;
  *s->last = a;
  s->last = &a->next;
  return true;
}
bool session_cancel(session *s, int id) {
  for (ask **at = &s->first; *at; at = &(*at)->next)
    if ((*at)->id == id) {
      ask *gone = *at;
      *at = gone->next;
      if (!*at)
        s->last = at;
      gone->next = NULL;
      ask_free(gone);
      return true;
    }
  return false;
}
static ask *pop(session *s) {
  ask *a = s->first;
  if (a) {
    s->first = a->next;
    if (!s->first)
      s->last = &s->first;
    a->next = NULL;
  }
  return a;
}
size_t session_run(session *s) {
  size_t n = 0;
  for (ask *a; (a = pop(s)); n++) {
    size_t size = strlen(a->question) + strlen(a->on->host) + 32;
    char *answer = malloc(size);
    if (answer) {
      int len = snprintf(answer, size, "%s@%s#%d/%d", a->question, a->on->host,
                         a->on->id, a->on->uses);
      for (int i = 0; i < len && answer[i] != '@'; i++)
        answer[i] = (char)toupper((unsigned char)answer[i]);
      a->done(a->context, a->id, answer);
    }
    free(answer);
    ask_free(a);
  }
  return n;
}
void session_free(session *s) {
  if (!s)
    return;
  for (ask *a; (a = pop(s));)
    ask_free(a);
  free(s);
}
