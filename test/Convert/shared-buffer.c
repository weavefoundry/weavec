// Buffers that slices share, counted with atomics (RFC 0064).
// RUN: %convert %s
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct buf {
  atomic_uint refcnt;
  size_t len;
  unsigned char *data;
};
struct slice {
  struct buf *buf;
  size_t off, len;
};
static struct buf *buf_new(const void *p, size_t n) {
  struct buf *b = malloc(sizeof(*b));
  if (b == NULL)
    return NULL;
  b->data = malloc(n ? n : 1);
  if (b->data == NULL) {
    free(b);
    return NULL;
  }
  memcpy(b->data, p, n);
  b->len = n;
  atomic_init(&b->refcnt, 1);
  return b;
}
static struct buf *buf_get(struct buf *b) {
  atomic_fetch_add_explicit(&b->refcnt, 1, memory_order_relaxed);
  return b;
}
static void buf_put(struct buf *b) {
  if (atomic_fetch_sub_explicit(&b->refcnt, 1, memory_order_acq_rel) == 1) {
    free(b->data);
    free(b);
  }
}
static int slice_init(struct slice *s, struct buf *b, size_t off, size_t len) {
  if (off > b->len || len > b->len - off)
    return -1;
  s->buf = buf_get(b);
  s->off = off;
  s->len = len;
  return 0;
}
static void slice_free(struct slice *s) {
  if (s->buf)
    buf_put(s->buf);
  s->buf = NULL;
}
static void slice_print(const struct slice *s) {
  printf("[%.*s]\n", (int)s->len, (const char *)s->buf->data + s->off);
}
int main(void) {
  const char *text = "hello shared world";
  struct buf *b = buf_new(text, strlen(text));
  if (!b)
    return 1;
  struct slice parts[3];
  memset(parts, 0, sizeof parts);
  if (slice_init(&parts[0], b, 0, 5) || slice_init(&parts[1], b, 6, 6) ||
      slice_init(&parts[2], b, 13, 5))
    return 1;
  printf("%d\n", slice_init(&parts[0], b, 100, 5));
  printf("refs %u\n", atomic_load(&b->refcnt));
  buf_put(b);
  for (int i = 0; i < 3; i++)
    slice_print(&parts[i]);
  for (int i = 0; i < 3; i++)
    slice_free(&parts[i]);
  return 0;
}
