// RFC 0043: a string interning table, written as a C programmer would,
// with no annotation but the owners and the counts; it runs clean.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

/* Ids are indices into an array of owned strings; a table of ids finds one. */
struct interner {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) strings;
  size_t len, cap;
  uint32_t *WEAVEC_OWNED WEAVEC_COUNTED_BY(nslots) slots;
  size_t nslots;
};

static uint32_t hash(const char *WEAVEC_NULL_TERMINATED s) {
  uint32_t h = 2166136261u;
  while (*s)
    h = (h ^ (unsigned char)*s++) * 16777619u;
  return h;
}

struct interner *WEAVEC_OWNED interner_new(void) {
  struct interner *in = calloc(1, sizeof *in);
  if (!in)
    goto fail;
  in->cap = 0;
  in->strings = calloc(16, sizeof *in->strings);
  if (!in->strings)
    goto fail;
  in->cap = 16;
  in->slots = calloc(64, sizeof *in->slots);
  if (!in->slots)
    goto fail;
  in->nslots = 64;
  return in;
fail:
  if (in) {
    free(in->strings);
    free(in->slots);
  }
  free(in);
  return NULL;
}

void interner_free(struct interner *WEAVEC_OWNED in) {
  if (!in)
    return;
  for (size_t i = 0; i < in->len; i++) {
    free(in->strings[i]);
    in->strings[i] = NULL;
  }
  free(in->strings);
  free(in->slots);
  free(in);
}

static int grow_strings(struct interner *in) {
  size_t cap = in->cap * 2;
  char *WEAVEC_OWNED *strings = realloc(in->strings, cap * sizeof *strings);
  if (!strings)
    return -1;
  in->strings = strings;
  in->cap = cap;
  return 0;
}

static int rehash(struct interner *in) {
  size_t n = in->nslots * 2;
  uint32_t *slots = calloc(n, sizeof *slots);
  if (!slots)
    return -1;
  for (size_t id = 0; id < in->len; id++) {
    const char *s = in->strings[id];
    if (!s)
      continue;
    size_t i = hash(s) % n;
    while (slots[i])
      i = (i + 1) % n;
    slots[i] = (uint32_t)id + 1;
  }
  free(in->slots);
  in->slots = slots;
  in->nslots = n;
  return 0;
}

int64_t intern(struct interner *in, const char *WEAVEC_NULL_TERMINATED s) {
  if (in->len * 2 >= in->nslots && rehash(in))
    return -1;
  if (in->len == in->cap && grow_strings(in))
    return -1;
  size_t i = hash(s) % in->nslots;
  while (in->slots[i]) {
    const char *have = in->strings[in->slots[i] - 1];
    if (have && strcmp(have, s) == 0)
      return in->slots[i] - 1;
    i = (i + 1) % in->nslots;
  }
  char *copy = strdup(s);
  if (!copy)
    return -1;
  in->strings[in->len] = copy;
  in->slots[i] = (uint32_t)++in->len;
  return (int64_t)in->len - 1;
}

const char *WEAVEC_NULL_TERMINATED_OR_NULL
interner_get(const struct interner *in WEAVEC_LIFETIMEBOUND, size_t id) {
  return id < in->len ? in->strings[id] : NULL;
}

int main(void) {
  struct interner *in = interner_new();
  if (!in)
    return 1;
  char buf[16];
  for (int i = 0; i < 100; i++) {
    snprintf(buf, sizeof buf, "s%d", i % 40);
    intern(in, buf);
  }
  const char *s = interner_get(in, 7);
  printf("%zu %s\n", in->len, s ? s : "?");
  interner_free(in);
  return 0;
}
