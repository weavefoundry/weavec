// Requests that are parsed and routed to handlers with a context, in
// several files: a parser that says with its result whether it made one
// (RFC 0063, amendment 12).
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/buf.c %t/main.c %t/request.c %t/routes.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/buf.h --check-prefix=BUF_H
// RUN: FileCheck %s --input-file=%t/request.h --check-prefix=REQUEST_H
// RUN: %weavec_cc -O1 -fno-weavec %t/buf.c %t/main.c %t/request.c %t/routes.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/buf.c %t/main.c %t/request.c %t/routes.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}POST /notes: 201 1{{$}}
// OUT-NEXT: {{^}}POST /notes: 201 2{{$}}
// OUT-NEXT: {{^}}GET /notes: 200 2=second,1=first{{$}}
// OUT-NEXT: {{^}}GET /notes/1: 200 first{{$}}
// OUT-NEXT: {{^}}PUT /notes/1: 204 {{$}}
// OUT-NEXT: {{^}}PATCH /notes/1: 405 {{$}}
// OUT-NEXT: {{^}}DELETE /notes/2: 204 {{$}}
// OUT-NEXT: {{^}}DELETE /notes/2: 404 {{$}}
// OUT-NEXT: {{^}}GET /notes: 200 1=new{{$}}
// OUT-NEXT: {{^}}GET /other: 404 {{$}}
// OUT-NEXT: {{^}}more is needed{{$}}
// REQUEST_H: int request_parse(const char *text, size_t len, size_t *used,
// REQUEST_H-SAME: request *WEAVEC_OWNED_IF(return > 0) *out);
// BUF_H: char *WEAVEC_OWNED buf_take(buf *b);
// BUF_H-NEXT: void buf_free(buf *WEAVEC_DROPS b);
//--- buf.h
#ifndef BUF_H
#define BUF_H
#include <stdbool.h>
#include <stddef.h>
typedef struct buf {
  char *data;
  size_t len, cap;
} buf;
void buf_init(buf *b);
bool buf_add(buf *b, const char *s, size_t n);
bool buf_puts(buf *b, const char *s);
bool buf_printf_int(buf *b, long v);
char *buf_take(buf *b);
void buf_free(buf *b);
#endif
//--- request.h
#ifndef REQUEST_H
#define REQUEST_H
#include <stdbool.h>
#include <stddef.h>
typedef struct header {
  char *name, *value;
  struct header *next;
} header;
typedef struct request {
  char *method, *path;
  header *headers;
  char *body;
  size_t body_len;
} request;
/* 1: a request, 0: more is needed, -1: it is none. */
int request_parse(const char *text, size_t len, size_t *used, request **out);
const char *request_header(const request *r, const char *name);
void request_free(request *r);
#endif
//--- routes.h
#ifndef ROUTES_H
#define ROUTES_H
#include "buf.h"
#include "request.h"
typedef struct params {
  char *names[4], *values[4];
  int n;
} params;
typedef int (*handler)(void *context, const request *r, const params *p,
                       buf *out);
typedef struct routes routes;
routes *routes_new(void);
bool routes_add(routes *r, const char *method, const char *pattern, handler run,
                void *context);
int routes_run(const routes *r, const request *q, buf *out);
const char *params_get(const params *p, const char *name);
void routes_free(routes *r);
#endif
//--- buf.c
#include "buf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void buf_init(buf *b) {
  b->data = NULL;
  b->len = b->cap = 0;
}
bool buf_add(buf *b, const char *s, size_t n) {
  if (b->len + n + 1 > b->cap) {
    size_t cap = b->cap ? b->cap * 2 : 16;
    while (cap < b->len + n + 1)
      cap *= 2;
    char *data = realloc(b->data, cap);
    if (!data)
      return false;
    b->data = data;
    b->cap = cap;
  }
  memcpy(b->data + b->len, s, n);
  b->len += n;
  b->data[b->len] = 0;
  return true;
}
bool buf_puts(buf *b, const char *s) { return buf_add(b, s, strlen(s)); }
bool buf_printf_int(buf *b, long v) {
  char text[32];
  int n = snprintf(text, sizeof text, "%ld", v);
  return n > 0 && buf_add(b, text, (size_t)n);
}
char *buf_take(buf *b) {
  char *data = b->data ? b->data : calloc(1, 1);
  buf_init(b);
  return data;
}
void buf_free(buf *b) {
  free(b->data);
  buf_init(b);
}
//--- main.c
#include "buf.h"
#include "request.h"
#include "routes.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct note {
  int id;
  char *text;
  struct note *next;
} note;
typedef struct notes {
  note *first;
  int last_id;
} notes;
static note *find(notes *n, const char *id) {
  int want = id ? atoi(id) : 0;
  for (note *at = n->first; at; at = at->next)
    if (at->id == want)
      return at;
  return NULL;
}
static int list(void *context, const request *r, const params *p, buf *out) {
  notes *n = context;
  (void)r;
  (void)p;
  for (note *at = n->first; at; at = at->next) {
    buf_printf_int(out, at->id);
    buf_puts(out, "=");
    buf_puts(out, at->text);
    buf_puts(out, at->next ? "," : "");
  }
  return 200;
}
static int create(void *context, const request *r, const params *p, buf *out) {
  notes *n = context;
  (void)p;
  if (!r->body)
    return 400;
  note *made = calloc(1, sizeof *made);
  if (!made)
    return 500;
  made->text = strdup(r->body);
  if (!made->text) {
    free(made);
    return 500;
  }
  made->id = ++n->last_id;
  made->next = n->first;
  n->first = made;
  buf_printf_int(out, made->id);
  return 201;
}
static int show(void *context, const request *r, const params *p, buf *out) {
  note *at = find(context, params_get(p, "id"));
  (void)r;
  if (!at)
    return 404;
  buf_puts(out, at->text);
  return 200;
}
static int edit(void *context, const request *r, const params *p, buf *out) {
  note *at = find(context, params_get(p, "id"));
  (void)out;
  if (!at)
    return 404;
  char *text = strdup(r->body ? r->body : "");
  if (!text)
    return 500;
  free(at->text);
  at->text = text;
  return 204;
}
static int delete_note(void *context, const request *r, const params *p,
                       buf *out) {
  notes *n = context;
  const char *id = params_get(p, "id");
  (void)r;
  (void)out;
  for (note **at = &n->first; *at; at = &(*at)->next)
    if ((*at)->id == atoi(id)) {
      note *gone = *at;
      *at = gone->next;
      free(gone->text);
      free(gone);
      return 204;
    }
  return 404;
}
int main(void) {
  notes n = {0};
  routes *r = routes_new();
  if (!r)
    return 1;
  bool ok = routes_add(r, "GET", "/notes", list, &n) &&
            routes_add(r, "POST", "/notes", create, &n) &&
            routes_add(r, "GET", "/notes/:id", show, &n) &&
            routes_add(r, "PUT", "/notes/:id", edit, &n) &&
            routes_add(r, "DELETE", "/notes/:id", delete_note, &n);
  const char *input =
      "POST /notes HTTP/1.1\r\nContent-Length: 5\r\n\r\nfirst"
      "POST /notes HTTP/1.1\r\nHost: x\r\ncontent-length: 6\r\n\r\nsecond"
      "GET /notes HTTP/1.1\r\n\r\n"
      "GET /notes/1 HTTP/1.1\r\n\r\n"
      "PUT /notes/1 HTTP/1.1\r\nContent-Length: 3\r\n\r\nnew"
      "PATCH /notes/1 HTTP/1.1\r\n\r\n"
      "DELETE /notes/2 HTTP/1.1\r\n\r\n"
      "DELETE /notes/2 HTTP/1.1\r\n\r\n"
      "GET /notes HTTP/1.1\r\n\r\n"
      "GET /other HTTP/1.1\r\n\r\n"
      "GET /notes HTTP/1.1\r\nbroken";
  size_t len = strlen(input), at = 0;
  buf out;
  buf_init(&out);
  while (ok && at < len) {
    request *q;
    size_t used = 0;
    int got = request_parse(input + at, len - at, &used, &q);
    if (got <= 0) {
      printf("%s\n", got ? "bad request" : "more is needed");
      break;
    }
    int status = routes_run(r, q, &out);
    char *text = buf_take(&out);
    printf("%s %s: %d %s\n", q->method, q->path, status, text ? text : "");
    free(text);
    request_free(q);
    at += used;
  }
  while (n.first) {
    note *next = n.first->next;
    free(n.first->text);
    free(n.first);
    n.first = next;
  }
  buf_free(&out);
  routes_free(r);
  return 0;
}
//--- request.c
#include "request.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
static char *copy(const char *from, const char *to) {
  while (from < to && *from == ' ')
    from++;
  while (to > from && (to[-1] == ' ' || to[-1] == '\r'))
    to--;
  char *s = malloc((size_t)(to - from) + 1);
  if (!s)
    return NULL;
  memcpy(s, from, (size_t)(to - from));
  s[to - from] = 0;
  return s;
}
static const char *line_end(const char *at, const char *end) {
  return at < end ? memchr(at, '\n', (size_t)(end - at)) : NULL;
}
static bool add_header(request *r, const char *from, const char *to) {
  const char *colon = memchr(from, ':', (size_t)(to - from));
  if (!colon)
    return false;
  header *h = calloc(1, sizeof *h);
  if (!h)
    return false;
  h->name = copy(from, colon);
  h->value = copy(colon + 1, to);
  if (!h->name || !h->value) {
    free(h->name);
    free(h->value);
    free(h);
    return false;
  }
  header **end = &r->headers;
  while (*end)
    end = &(*end)->next;
  *end = h;
  return true;
}
const char *request_header(const request *r, const char *name) {
  for (const header *h = r->headers; h; h = h->next)
    if (strcasecmp(h->name, name) == 0)
      return h->value;
  return NULL;
}
void request_free(request *r) {
  if (!r)
    return;
  for (header *h = r->headers; h;) {
    header *next = h->next;
    free(h->name);
    free(h->value);
    free(h);
    h = next;
  }
  free(r->method);
  free(r->path);
  free(r->body);
  free(r);
}
int request_parse(const char *text, size_t len, size_t *used, request **out) {
  const char *end = text + len, *at = text;
  const char *stop = line_end(at, end);
  *out = NULL;
  if (!stop)
    return 0;
  const char *space = memchr(at, ' ', (size_t)(stop - at));
  if (!space)
    return -1;
  const char *second = memchr(space + 1, ' ', (size_t)(stop - space - 1));
  if (!second)
    return -1;
  request *r = calloc(1, sizeof *r);
  if (!r)
    return -1;
  r->method = copy(at, space);
  r->path = copy(space + 1, second);
  if (!r->method || !r->path)
    goto bad;
  for (at = stop + 1;; at = stop + 1) {
    stop = line_end(at, end);
    if (!stop)
      goto more;
    if (stop == at || (stop == at + 1 && *at == '\r'))
      break;
    if (!add_header(r, at, stop))
      goto bad;
  }
  at = stop + 1;
  const char *length = request_header(r, "content-length");
  if (length) {
    long n = strtol(length, NULL, 10);
    if (n < 0 || n > 65536)
      goto bad;
    if (end - at < n)
      goto more;
    r->body = malloc((size_t)n + 1);
    if (!r->body)
      goto bad;
    memcpy(r->body, at, (size_t)n);
    r->body[n] = 0;
    r->body_len = (size_t)n;
    at += n;
  }
  *used = (size_t)(at - text);
  *out = r;
  return 1;
more:
  request_free(r);
  return 0;
bad:
  request_free(r);
  return -1;
}
//--- routes.c
#include "routes.h"
#include <stdlib.h>
#include <string.h>
typedef struct route {
  char *method, *pattern;
  handler run;
  void *context;
} route;
struct routes {
  route *items;
  size_t n, cap;
};
routes *routes_new(void) { return calloc(1, sizeof(routes)); }
bool routes_add(routes *r, const char *method, const char *pattern, handler run,
                void *context) {
  if (r->n == r->cap) {
    size_t cap = r->cap ? r->cap * 2 : 2;
    route *items = realloc(r->items, cap * sizeof *items);
    if (!items)
      return false;
    r->items = items;
    r->cap = cap;
  }
  route *at = &r->items[r->n];
  at->method = strdup(method);
  at->pattern = strdup(pattern);
  at->run = run;
  at->context = context;
  if (!at->method || !at->pattern) {
    free(at->method);
    free(at->pattern);
    return false;
  }
  r->n++;
  return true;
}
static void params_clear(params *p) {
  for (int i = 0; i < p->n; i++) {
    free(p->names[i]);
    free(p->values[i]);
  }
  p->n = 0;
}
const char *params_get(const params *p, const char *name) {
  for (int i = 0; i < p->n; i++)
    if (strcmp(p->names[i], name) == 0)
      return p->values[i];
  return NULL;
}
static bool params_add(params *p, const char *name, size_t nlen,
                       const char *value, size_t vlen) {
  if (p->n == 4)
    return false;
  char *a = strndup(name, nlen), *b = strndup(value, vlen);
  if (!a || !b) {
    free(a);
    free(b);
    return false;
  }
  p->names[p->n] = a;
  p->values[p->n] = b;
  p->n++;
  return true;
}
static bool match(const char *pattern, const char *path, params *p) {
  while (*pattern && *path) {
    if (*pattern == ':') {
      size_t n = strcspn(pattern + 1, "/"), v = strcspn(path, "/");
      if (v == 0 || !params_add(p, pattern + 1, n, path, v))
        return false;
      pattern += n + 1;
      path += v;
    } else if (*pattern++ != *path++) {
      return false;
    }
  }
  return *pattern == *path;
}
int routes_run(const routes *r, const request *q, buf *out) {
  bool other = false;
  for (size_t i = 0; i < r->n; i++) {
    const route *at = &r->items[i];
    params p = {.n = 0};
    if (match(at->pattern, q->path, &p)) {
      if (strcmp(at->method, q->method) == 0) {
        int status = at->run(at->context, q, &p, out);
        params_clear(&p);
        return status;
      }
      other = true;
    }
    params_clear(&p);
  }
  return other ? 405 : 404;
}
void routes_free(routes *r) {
  if (!r)
    return;
  for (size_t i = 0; i < r->n; i++) {
    free(r->items[i].method);
    free(r->items[i].pattern);
  }
  free(r->items);
  free(r);
}
