// A mail queue: messages with a list of recipients, removed through the address
// of a link, a heap of timers, and a log that grows.
// RUN: %convert %s
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct rcpt {
  char *addr;
  int tries;
  bool done;
  struct rcpt *next;
};
struct message {
  unsigned id;
  char *from;
  char *body;
  struct rcpt *rcpts;
  int pending;
  struct message *next;
};
struct domain {
  char *name;
  int limit, active;
  struct domain *next;
};
struct timer {
  long when;
  unsigned id;
};
struct queue {
  struct message *messages;
  struct domain *domains;
  struct timer *heap;
  size_t n, cap;
  unsigned next_id;
  char *log;
  size_t log_len, log_cap;
};

static void *check(void *p) {
  if (!p) {
    fprintf(stderr, "out of memory\n");
    exit(1);
  }
  return p;
}
static char *copy(const char *s) { return check(strdup(s)); }

static void logf_(struct queue *q, const char *fmt, ...) {
  char line[256];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  if (n < 0)
    return;
  size_t len = strlen(line);
  if (q->log_len + len + 1 > q->log_cap) {
    size_t cap = q->log_cap ? q->log_cap * 2 : 128;
    while (cap < q->log_len + len + 1)
      cap *= 2;
    char *p = realloc(q->log, cap);
    if (!p)
      return;
    q->log = p;
    q->log_cap = cap;
  }
  memcpy(q->log + q->log_len, line, len + 1);
  q->log_len += len;
}

static void push_timer(struct queue *q, long when, unsigned id) {
  if (q->n == q->cap) {
    size_t cap = q->cap ? q->cap * 2 : 4;
    q->heap = check(realloc(q->heap, cap * sizeof *q->heap));
    q->cap = cap;
  }
  size_t i = q->n++;
  while (i > 0 && q->heap[(i - 1) / 2].when > when) {
    q->heap[i] = q->heap[(i - 1) / 2];
    i = (i - 1) / 2;
  }
  q->heap[i] = (struct timer){when, id};
}

static bool pop_timer(struct queue *q, struct timer *out) {
  if (q->n == 0)
    return false;
  *out = q->heap[0];
  struct timer last = q->heap[--q->n];
  size_t i = 0;
  for (;;) {
    size_t c = 2 * i + 1;
    if (c >= q->n)
      break;
    if (c + 1 < q->n && q->heap[c + 1].when < q->heap[c].when)
      c++;
    if (last.when <= q->heap[c].when)
      break;
    q->heap[i] = q->heap[c];
    i = c;
  }
  if (q->n)
    q->heap[i] = last;
  return true;
}

static struct domain *domain_for(struct queue *q, const char *addr) {
  const char *at = strchr(addr, '@');
  const char *name = at ? at + 1 : "local";
  for (struct domain *d = q->domains; d; d = d->next)
    if (strcmp(d->name, name) == 0)
      return d;
  struct domain *d = check(calloc(1, sizeof *d));
  d->name = copy(name);
  d->limit = 2;
  d->next = q->domains;
  q->domains = d;
  return d;
}

static unsigned submit(struct queue *q, long now, const char *from,
                       const char *const *to, const char *body) {
  struct message *m = check(calloc(1, sizeof *m));
  m->id = ++q->next_id;
  m->from = copy(from);
  m->body = copy(body);
  struct rcpt **tail = &m->rcpts;
  for (; *to; to++) {
    struct rcpt *r = check(calloc(1, sizeof *r));
    r->addr = copy(*to);
    *tail = r;
    tail = &r->next;
    m->pending++;
  }
  m->next = q->messages;
  q->messages = m;
  push_timer(q, now, m->id);
  logf_(q, "%ld queued %u from %s\n", now, m->id, from);
  return m->id;
}

static struct message *find(struct queue *q, unsigned id) {
  for (struct message *m = q->messages; m; m = m->next)
    if (m->id == id)
      return m;
  return NULL;
}

static void free_message(struct message *m) {
  while (m->rcpts) {
    struct rcpt *r = m->rcpts;
    m->rcpts = r->next;
    free(r->addr);
    free(r);
  }
  free(m->from);
  free(m->body);
  free(m);
}

static void remove_message(struct queue *q, unsigned id) {
  for (struct message **at = &q->messages; *at; at = &(*at)->next)
    if ((*at)->id == id) {
      struct message *gone = *at;
      *at = gone->next;
      free_message(gone);
      return;
    }
}

static bool send_to(const struct message *m, const struct rcpt *r, long now) {
  unsigned h = m->id * 31 + (unsigned)r->tries * 7 + (unsigned)now;
  for (const char *p = r->addr; *p; p++)
    h = h * 33 + (unsigned char)*p;
  return h % 3 != 0;
}

static void deliver(struct queue *q, struct message *m, long now) {
  long again = 0;
  for (struct rcpt *r = m->rcpts; r; r = r->next) {
    if (r->done)
      continue;
    struct domain *d = domain_for(q, r->addr);
    if (d->active >= d->limit) {
      again = now + 1;
      continue;
    }
    d->active++;
    r->tries++;
    if (send_to(m, r, now)) {
      r->done = true;
      m->pending--;
      logf_(q, "%ld sent %u to %s\n", now, m->id, r->addr);
    } else if (r->tries >= 4) {
      r->done = true;
      m->pending--;
      logf_(q, "%ld bounced %u for %s\n", now, m->id, r->addr);
    } else {
      long wait = 1L << r->tries;
      if (!again || now + wait < again)
        again = now + wait;
      logf_(q, "%ld deferred %u for %s\n", now, m->id, r->addr);
    }
  }
  for (struct domain *d = q->domains; d; d = d->next)
    d->active = 0;
  if (m->pending == 0) {
    logf_(q, "%ld done %u\n", now, m->id);
    remove_message(q, m->id);
  } else if (again) {
    push_timer(q, again, m->id);
  }
}

static void run(struct queue *q) {
  struct timer t;
  while (pop_timer(q, &t)) {
    struct message *m = find(q, t.id);
    if (m)
      deliver(q, m, t.when);
  }
}

static void queue_free(struct queue *q) {
  while (q->messages) {
    struct message *m = q->messages;
    q->messages = m->next;
    free_message(m);
  }
  while (q->domains) {
    struct domain *d = q->domains;
    q->domains = d->next;
    free(d->name);
    free(d);
  }
  free(q->heap);
  free(q->log);
}

int main(void) {
  struct queue q = {0};
  const char *const a[] = {"ann@x.org", "bob@x.org", "cy@x.org", "dee@y.net",
                           NULL};
  const char *const b[] = {"eve", "bob@x.org", NULL};
  submit(&q, 1, "root", a, "hello");
  submit(&q, 2, "ann@x.org", b, "re: hello");
  run(&q);
  fputs(q.log, stdout);
  size_t domains = 0;
  for (struct domain *d = q.domains; d; d = d->next)
    domains++;
  printf("%zu domains, %s left\n", domains, q.messages ? "some" : "none");
  queue_free(&q);
  return 0;
}
