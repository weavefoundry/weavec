// A pipeline of filters, each with a next one, its own state and the
// functions that write, flush and destroy it.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct filter filter;
struct filter {
  const char *name;
  bool (*write)(filter *f, const unsigned char *data, size_t n);
  bool (*flush)(filter *f);
  void (*destroy)(void *state);
  void *state;
  filter *next;
  size_t in;
};

static bool pass(filter *f, const void *data, size_t n) {
  filter *to = f->next;
  if (!to || n == 0)
    return true;
  to->in += n;
  return to->write(to, data, n);
}

static filter *filter_new(const char *name, void *state) {
  filter *f = calloc(1, sizeof *f);
  if (!f) {
    free(state);
    return NULL;
  }
  f->name = name;
  f->state = state;
  f->destroy = free;
  return f;
}

/* upper case */
static bool upper_write(filter *f, const unsigned char *data, size_t n) {
  unsigned char buf[64];
  while (n > 0) {
    size_t k = n < sizeof buf ? n : sizeof buf;
    for (size_t i = 0; i < k; i++)
      buf[i] = (unsigned char)toupper(data[i]);
    if (!pass(f, buf, k))
      return false;
    data += k;
    n -= k;
  }
  return true;
}
static filter *upper_filter(void) {
  filter *f = filter_new("upper", NULL);
  if (f)
    f->write = upper_write;
  return f;
}

/* run lengths */
struct rle {
  int last;
  unsigned run;
};
static bool rle_emit(filter *f) {
  struct rle *s = f->state;
  if (s->run == 0)
    return true;
  char out[24];
  int n = s->run == 1 ? snprintf(out, sizeof out, "%c", s->last)
                      : snprintf(out, sizeof out, "%u%c", s->run, s->last);
  s->run = 0;
  return pass(f, out, (size_t)n);
}
static bool rle_write(filter *f, const unsigned char *data, size_t n) {
  struct rle *s = f->state;
  for (size_t i = 0; i < n; i++) {
    if (s->run && data[i] == s->last) {
      s->run++;
      continue;
    }
    if (!rle_emit(f))
      return false;
    s->last = data[i];
    s->run = 1;
  }
  return true;
}
static filter *rle_filter(void) {
  struct rle *s = calloc(1, sizeof *s);
  if (!s)
    return NULL;
  filter *f = filter_new("rle", s);
  if (!f)
    return NULL;
  f->write = rle_write;
  f->flush = rle_emit;
  return f;
}

/* base 64 */
struct b64 {
  unsigned char pending[3];
  size_t have;
};
static const char digits[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static bool b64_group(filter *f, size_t have) {
  struct b64 *s = f->state;
  uint32_t v = 0;
  for (size_t i = 0; i < 3; i++)
    v = v << 8 | (i < have ? s->pending[i] : 0);
  char out[4];
  for (size_t i = 0; i < 4; i++)
    out[i] = i <= have ? digits[v >> (18 - 6 * i) & 63] : '=';
  s->have = 0;
  return pass(f, out, 4);
}
static bool b64_write(filter *f, const unsigned char *data, size_t n) {
  struct b64 *s = f->state;
  for (size_t i = 0; i < n; i++) {
    s->pending[s->have++] = data[i];
    if (s->have == 3 && !b64_group(f, 3))
      return false;
  }
  return true;
}
static bool b64_flush(filter *f) {
  struct b64 *s = f->state;
  return s->have == 0 || b64_group(f, s->have);
}
static filter *b64_filter(void) {
  struct b64 *s = calloc(1, sizeof *s);
  filter *f = s ? filter_new("base64", s) : NULL;
  if (f) {
    f->write = b64_write;
    f->flush = b64_flush;
  }
  return f;
}

/* collects */
struct sink {
  char *data;
  size_t len, cap;
};
static bool sink_write(filter *f, const unsigned char *data, size_t n) {
  struct sink *s = f->state;
  if (s->len + n + 1 > s->cap) {
    size_t cap = s->cap ? s->cap * 2 : 32;
    while (cap < s->len + n + 1)
      cap *= 2;
    char *grown = realloc(s->data, cap);
    if (!grown)
      return false;
    s->data = grown;
    s->cap = cap;
  }
  memcpy(s->data + s->len, data, n);
  s->len += n;
  s->data[s->len] = '\0';
  return true;
}
static void sink_destroy(void *state) {
  struct sink *s = state;
  free(s->data);
  free(s);
}
static filter *sink_filter(void) {
  struct sink *s = calloc(1, sizeof *s);
  if (!s)
    return NULL;
  filter *f = filter_new("sink", s);
  if (!f)
    return NULL;
  f->write = sink_write;
  f->destroy = sink_destroy;
  return f;
}

typedef struct {
  filter *first, *last;
  bool failed;
} pipeline;

static bool append(pipeline *p, filter *f) {
  if (!f) {
    p->failed = true;
    return false;
  }
  if (p->last)
    p->last->next = f;
  else
    p->first = f;
  p->last = f;
  return true;
}
static bool feed(pipeline *p, const char *text) {
  size_t n = strlen(text);
  if (p->failed || !p->first)
    return false;
  p->first->in += n;
  return p->first->write(p->first, (const unsigned char *)text, n);
}
static bool finish(pipeline *p) {
  for (filter *f = p->first; f; f = f->next)
    if (f->flush && !f->flush(f))
      return false;
  return true;
}
static char *take(pipeline *p) {
  if (!p->last || p->last->write != sink_write)
    return NULL;
  struct sink *s = p->last->state;
  char *out = s->data;
  s->data = NULL;
  s->len = s->cap = 0;
  return out;
}
static bool remove_named(pipeline *p, const char *name) {
  filter *prev = NULL;
  for (filter *f = p->first; f; prev = f, f = f->next) {
    if (strcmp(f->name, name) != 0)
      continue;
    if (prev)
      prev->next = f->next;
    else
      p->first = f->next;
    if (p->last == f)
      p->last = prev;
    f->destroy(f->state);
    free(f);
    return true;
  }
  return false;
}
static void pipeline_free(pipeline *p) {
  filter *f = p->first;
  while (f) {
    filter *next = f->next;
    f->destroy(f->state);
    free(f);
    f = next;
  }
  p->first = p->last = NULL;
}

int main(void) {
  pipeline p = {0};
  append(&p, upper_filter());
  append(&p, rle_filter());
  append(&p, b64_filter());
  append(&p, sink_filter());
  const char *parts[] = {"aaab", "bbc", "", "ccccdaaaaaaaaaaaa", "a!"};
  for (int round = 0; round < 3; round++) {
    bool ok = true;
    for (size_t i = 0; i < sizeof parts / sizeof *parts; i++)
      ok = ok && feed(&p, parts[i]);
    ok = ok && finish(&p);
    char *out = take(&p);
    printf("%d %s\n", ok, out ? out : "(nothing)");
    free(out);
    for (const filter *f = p.first; f; f = f->next)
      printf("  %s %zu\n", f->name, f->in);
    if (round == 0)
      printf("removed %d\n", remove_named(&p, "base64"));
    if (round == 1)
      printf("removed %d\n", remove_named(&p, "upper"));
  }
  printf("removed %d %d\n", remove_named(&p, "nothing"),
         remove_named(&p, "sink"));
  pipeline_free(&p);
  return p.failed;
}
