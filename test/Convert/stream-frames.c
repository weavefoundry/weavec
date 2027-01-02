// Frames of several streams over one connection, with flow control and
// queues of chunks.
// RUN: %convert %s
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct chunk {
  struct chunk *next;
  size_t len, off;
  uint8_t data[];
};
struct queue {
  struct chunk *head, **tail;
  size_t bytes;
};
struct stream {
  struct stream *next;
  uint8_t id;
  struct queue out;
  size_t window;
  bool closing, closed;
  uint8_t *in;
  size_t in_len;
};
struct conn {
  struct stream *streams;
  uint8_t *wire;
  size_t wire_len, wire_cap;
  struct conn *peer;
  const char *name;
};
enum { DATA = 0, CREDIT = 1, END = 2 };

static void queue_init(struct queue *q) {
  q->head = NULL;
  q->tail = &q->head;
  q->bytes = 0;
}
static bool queue_put(struct queue *q, const void *data, size_t n) {
  struct chunk *c = malloc(sizeof *c + n);
  if (!c)
    return false;
  c->next = NULL;
  c->len = n;
  c->off = 0;
  memcpy(c->data, data, n);
  *q->tail = c;
  q->tail = &c->next;
  q->bytes += n;
  return true;
}
static size_t queue_take(struct queue *q, uint8_t *to, size_t max) {
  size_t n = 0;
  while (n < max && q->head) {
    struct chunk *c = q->head;
    size_t part = c->len - c->off;
    if (part > max - n)
      part = max - n;
    memcpy(to + n, c->data + c->off, part);
    c->off += part;
    n += part;
    if (c->off == c->len) {
      q->head = c->next;
      if (!q->head)
        q->tail = &q->head;
      free(c);
    }
  }
  q->bytes -= n;
  return n;
}
static void queue_clear(struct queue *q) {
  while (q->head) {
    struct chunk *c = q->head;
    q->head = c->next;
    free(c);
  }
  queue_init(q);
}
static struct stream *stream_of(struct conn *c, uint8_t id) {
  for (struct stream *s = c->streams; s; s = s->next)
    if (s->id == id)
      return s;
  struct stream *s = calloc(1, sizeof *s);
  if (!s)
    return NULL;
  s->id = id;
  s->window = 10;
  queue_init(&s->out);
  s->next = c->streams;
  c->streams = s;
  return s;
}
static bool send_frame(struct conn *c, uint8_t id, uint8_t kind,
                       const uint8_t *data, uint8_t n) {
  if (c->wire_len + n + 3u > c->wire_cap) {
    size_t cap = (c->wire_cap + n + 3u) * 2;
    uint8_t *wire = realloc(c->wire, cap);
    if (!wire)
      return false;
    c->wire = wire;
    c->wire_cap = cap;
  }
  uint8_t *at = c->wire + c->wire_len;
  at[0] = id;
  at[1] = kind;
  at[2] = n;
  if (n)
    memcpy(at + 3, data, n);
  c->wire_len += n + 3u;
  return true;
}
/* One round: each stream sends up to eight bytes. */
static bool pump(struct conn *c) {
  bool any = false;
  for (struct stream *s = c->streams; s; s = s->next) {
    uint8_t part[8];
    size_t max = s->window < sizeof part ? s->window : sizeof part;
    size_t n = queue_take(&s->out, part, max);
    if (n) {
      s->window -= n;
      any = send_frame(c, s->id, DATA, part, (uint8_t)n) || any;
    }
    if (s->closing && !s->closed && s->out.bytes == 0) {
      s->closed = true;
      any = send_frame(c, s->id, END, NULL, 0) || any;
    }
  }
  return any;
}
static void deliver(struct conn *from, size_t max) {
  struct conn *to = from->peer;
  size_t at = 0;
  while (from->wire_len - at >= 3 && at < max) {
    const uint8_t *f = from->wire + at;
    size_t n = f[2];
    if (from->wire_len - at < n + 3)
      break;
    struct stream *s = stream_of(to, f[0]);
    if (!s)
      break;
    if (f[1] == DATA) {
      uint8_t *in = realloc(s->in, s->in_len + n + 1);
      if (!in)
        break;
      memcpy(in + s->in_len, f + 3, n);
      s->in = in;
      s->in_len += n;
      s->in[s->in_len] = 0;
      uint8_t credit = (uint8_t)n;
      send_frame(to, s->id, CREDIT, &credit, 1);
    } else if (f[1] == CREDIT) {
      s->window += f[3];
    } else {
      printf("%s: stream %d ended with \"%s\"\n", to->name, s->id,
             s->in ? (const char *)s->in : "");
    }
    at += n + 3;
  }
  memmove(from->wire, from->wire + at, from->wire_len - at);
  from->wire_len -= at;
}
static void conn_free(struct conn *c) {
  while (c->streams) {
    struct stream *s = c->streams;
    c->streams = s->next;
    queue_clear(&s->out);
    free(s->in);
    free(s);
  }
  free(c->wire);
  c->wire = NULL;
  c->wire_len = c->wire_cap = 0;
}

int main(void) {
  struct conn a = {.name = "a"}, b = {.name = "b"};
  a.peer = &b;
  b.peer = &a;
  const char *const words[] = {"the first stream says a lot", "short",
                               "and one more that is long enough to wait"};
  for (uint8_t i = 0; i < 3; i++) {
    struct stream *s = stream_of(&a, i + 1);
    if (!s)
      break;
    for (const char *w = words[i]; *w;) {
      size_t n = strlen(w) < 6 ? strlen(w) : 6;
      queue_put(&s->out, w, n);
      w += n;
    }
    s->closing = true;
  }
  struct stream *back = stream_of(&b, 9);
  if (back) {
    queue_put(&back->out, "pong", 4);
    back->closing = true;
  }
  int rounds = 0;
  while (rounds < 50) {
    bool more = pump(&a);
    more = pump(&b) || more;
    if (!more && !a.wire_len && !b.wire_len)
      break;
    deliver(&a, 20);
    deliver(&b, 1000);
    rounds++;
  }
  printf("%d rounds\n", rounds);
  conn_free(&a);
  conn_free(&b);
  return 0;
}
