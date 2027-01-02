// Fragments of packets, in any order and overlapping, put together again.
// RUN: %convert %s
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct seg {
  struct seg *next;
  uint32_t seq;
  size_t len;
  unsigned char data[];
};
struct flow {
  char src[16], dst[16];
  uint32_t expect;
  struct seg *held;
  size_t held_bytes;
  char *out;
  size_t out_len, out_cap;
  int closed;
  struct flow *next;
};
struct table {
  struct flow *buckets[8];
  int count;
  size_t limit;
};

static unsigned hash(const char *a, const char *b) {
  unsigned h = 5381;
  while (*a)
    h = h * 33 ^ (unsigned char)*a++;
  while (*b)
    h = h * 33 ^ (unsigned char)*b++;
  return h % 8;
}
static struct flow *flow_get(struct table *t, const char *src, const char *dst,
                             uint32_t seq) {
  unsigned h = hash(src, dst);
  for (struct flow *f = t->buckets[h]; f; f = f->next)
    if (!strcmp(f->src, src) && !strcmp(f->dst, dst))
      return f;
  struct flow *f = calloc(1, sizeof *f);
  if (!f)
    return NULL;
  snprintf(f->src, sizeof f->src, "%s", src);
  snprintf(f->dst, sizeof f->dst, "%s", dst);
  f->expect = seq;
  f->next = t->buckets[h];
  t->buckets[h] = f;
  t->count++;
  return f;
}
static int deliver(struct flow *f, const unsigned char *data, size_t len) {
  if (f->out_len + len + 1 > f->out_cap) {
    size_t cap = (f->out_len + len + 1) * 2;
    char *out = realloc(f->out, cap);
    if (!out)
      return -1;
    f->out = out;
    f->out_cap = cap;
  }
  memcpy(f->out + f->out_len, data, len);
  f->out_len += len;
  f->out[f->out_len] = '\0';
  f->expect += (uint32_t)len;
  return 0;
}
static void drain(struct flow *f) {
  while (f->held && (int32_t)(f->held->seq - f->expect) <= 0) {
    struct seg *s = f->held;
    f->held = s->next;
    f->held_bytes -= s->len;
    uint32_t skip = f->expect - s->seq;
    if (skip < s->len)
      deliver(f, s->data + skip, s->len - skip);
    free(s);
  }
}
static int receive(struct table *t, struct flow *f, uint32_t seq,
                   const void *data, size_t len) {
  if ((int32_t)(seq + (uint32_t)len - f->expect) <= 0)
    return 0;
  if (f->held_bytes + len > t->limit)
    return -1;
  struct seg *s = malloc(sizeof *s + len);
  if (!s)
    return -1;
  s->seq = seq;
  s->len = len;
  memcpy(s->data, data, len);
  struct seg **at = &f->held;
  while (*at && (int32_t)((*at)->seq - seq) < 0)
    at = &(*at)->next;
  if (*at && (*at)->seq == seq) {
    if ((*at)->len >= len) {
      free(s);
      return 0;
    }
    struct seg *old = *at;
    s->next = old->next;
    *at = s;
    f->held_bytes += len - old->len;
    free(old);
  } else {
    s->next = *at;
    *at = s;
    f->held_bytes += len;
  }
  drain(f);
  return 1;
}
static void flow_free(struct flow *f) {
  while (f->held) {
    struct seg *s = f->held;
    f->held = s->next;
    free(s);
  }
  free(f->out);
  free(f);
}
static int reap(struct table *t) {
  int n = 0;
  for (int i = 0; i < 8; i++) {
    struct flow **at = &t->buckets[i];
    while (*at) {
      struct flow *f = *at;
      if (!f->closed) {
        at = &f->next;
        continue;
      }
      *at = f->next;
      flow_free(f);
      t->count--;
      n++;
    }
  }
  return n;
}
static void packet(struct table *t, const char *src, const char *dst,
                   uint32_t seq, const char *text, int fin) {
  struct flow *f = flow_get(t, src, dst, seq);
  if (!f)
    return;
  int r = receive(t, f, seq, text, strlen(text));
  if (fin)
    f->closed = 1;
  printf("%s>%s seq %u: %d, have \"%s\", holding %zu\n", src, dst, seq, r,
         f->out ? f->out : "", f->held_bytes);
}
int main(void) {
  struct table t = {.limit = 24};
  packet(&t, "a", "b", 100, "hello ", 0);
  packet(&t, "a", "b", 112, "again", 0);
  packet(&t, "c", "d", 4294967290u, "wrap", 0);
  packet(&t, "a", "b", 106, "world ", 0);
  packet(&t, "c", "d", 2, "around", 0);
  packet(&t, "c", "d", 4294967294u, "s all", 0);
  packet(&t, "a", "b", 100, "hello world", 0);
  packet(&t, "a", "b", 120, "x", 0);
  packet(&t, "a", "b", 120, "xyz", 0);
  packet(&t, "a", "b", 130, "far too much text to hold", 0);
  packet(&t, "a", "b", 117, "!!!", 1);
  int reaped = reap(&t);
  printf("reaped %d, %d left\n", reaped, t.count);
  packet(&t, "a", "b", 7, "new", 1);
  for (int i = 0; i < 8; i++)
    while (t.buckets[i]) {
      struct flow *f = t.buckets[i];
      t.buckets[i] = f->next;
      flow_free(f);
    }
  return 0;
}
