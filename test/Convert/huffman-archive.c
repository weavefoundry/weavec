// An archive of members packed with canonical Huffman codes.
// RUN: %convert %s
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct bits {
  uint8_t *data;
  size_t cap, n; /* in bits */
};
struct sym {
  struct sym *zero, *one;
  unsigned weight;
  int value;
};
struct heap {
  struct sym **at;
  int n;
};
struct member {
  struct member *next;
  char *name;
  size_t plain;
  struct bits packed;
};
struct archive {
  struct member *members;
};
struct reader {
  const struct bits *from;
  size_t at;
};

static bool put_bit(struct bits *b, unsigned bit) {
  if (b->n == b->cap * 8) {
    size_t cap = b->cap ? b->cap * 2 : 16;
    uint8_t *data = realloc(b->data, cap);
    if (!data)
      return false;
    memset(data + b->cap, 0, cap - b->cap);
    b->data = data;
    b->cap = cap;
  }
  if (bit)
    b->data[b->n / 8] |= (uint8_t)(1u << (b->n % 8));
  b->n++;
  return true;
}
static bool put_bits(struct bits *b, unsigned value, int n) {
  while (n-- > 0)
    if (!put_bit(b, value >> n & 1))
      return false;
  return true;
}
static int get_bit(struct reader *r) {
  if (r->at >= r->from->n)
    return -1;
  int bit = r->from->data[r->at / 8] >> (r->at % 8) & 1;
  r->at++;
  return bit;
}
static int get_bits(struct reader *r, int n) {
  int v = 0;
  while (n-- > 0) {
    int bit = get_bit(r);
    if (bit < 0)
      return -1;
    v = v << 1 | bit;
  }
  return v;
}
static struct sym *sym_new(int value, unsigned weight, struct sym *zero,
                           struct sym *one) {
  struct sym *s = malloc(sizeof *s);
  if (s)
    *s = (struct sym){zero, one, weight, value};
  return s;
}
static void sym_free(struct sym *s) {
  if (s) {
    sym_free(s->zero);
    sym_free(s->one);
    free(s);
  }
}
static bool lighter(const struct sym *a, const struct sym *b) {
  return a->weight != b->weight ? a->weight < b->weight : a->value < b->value;
}
static void heap_push(struct heap *h, struct sym *s) {
  int i = h->n++;
  h->at[i] = s;
  while (i > 0 && lighter(h->at[i], h->at[(i - 1) / 2])) {
    struct sym *t = h->at[i];
    h->at[i] = h->at[(i - 1) / 2];
    h->at[(i - 1) / 2] = t;
    i = (i - 1) / 2;
  }
}
static struct sym *heap_pop(struct heap *h) {
  struct sym *top = h->at[0];
  h->at[0] = h->at[--h->n];
  h->at[h->n] = NULL;
  for (int i = 0;;) {
    int k = 2 * i + 1;
    if (k >= h->n)
      break;
    if (k + 1 < h->n && lighter(h->at[k + 1], h->at[k]))
      k++;
    if (!lighter(h->at[k], h->at[i]))
      break;
    struct sym *t = h->at[i];
    h->at[i] = h->at[k];
    h->at[k] = t;
    i = k;
  }
  return top;
}
static void lengths(const struct sym *s, int depth, uint8_t *out) {
  if (!s->zero) {
    out[s->value] = (uint8_t)(depth ? depth : 1);
    return;
  }
  lengths(s->zero, depth + 1, out);
  lengths(s->one, depth + 1, out);
}
/* Code lengths for the 256 bytes and an end mark. */
static bool measure(const uint8_t *text, size_t n, uint8_t *out) {
  unsigned counts[257] = {0};
  counts[256] = 1;
  for (size_t i = 0; i < n; i++)
    counts[text[i]]++;
  struct heap h = {.at = calloc(257, sizeof *h.at)};
  bool ok = h.at != NULL;
  for (int i = 0; ok && i < 257; i++)
    if (counts[i]) {
      struct sym *s = sym_new(i, counts[i], NULL, NULL);
      if (s)
        heap_push(&h, s);
      else
        ok = false;
    }
  while (ok && h.n > 1) {
    struct sym *a = heap_pop(&h), *b = heap_pop(&h);
    struct sym *both = sym_new(a->value, a->weight + b->weight, a, b);
    if (!both) {
      sym_free(a);
      sym_free(b);
      ok = false;
      break;
    }
    heap_push(&h, both);
  }
  if (ok)
    lengths(h.at[0], 0, out);
  for (int i = 0; i < h.n; i++)
    sym_free(h.at[i]);
  free(h.at);
  return ok;
}
static void codes(const uint8_t *len, unsigned *out) {
  unsigned code = 0;
  for (int l = 1; l < 32; l++) {
    for (int i = 0; i < 257; i++)
      if (len[i] == l)
        out[i] = code++;
    code <<= 1;
  }
}
static bool pack(const uint8_t *text, size_t n, struct bits *out) {
  uint8_t len[257] = {0};
  unsigned code[257] = {0};
  if (!measure(text, n, len))
    return false;
  codes(len, code);
  bool ok = true;
  /* The lengths, with runs of zeros. */
  for (int i = 0; ok && i < 257;) {
    int run = 0;
    while (i + run < 257 && len[i + run] == 0 && run < 255)
      run++;
    if (run) {
      ok = put_bits(out, 0, 5) && put_bits(out, (unsigned)run, 8);
      i += run;
    } else {
      ok = put_bits(out, len[i++], 5);
    }
  }
  for (size_t i = 0; ok && i < n; i++)
    ok = put_bits(out, code[text[i]], len[text[i]]);
  return ok && put_bits(out, code[256], len[256]);
}
static uint8_t *unpack(const struct bits *in, size_t *n) {
  struct reader r = {in, 0};
  uint8_t len[257] = {0};
  unsigned code[257] = {0};
  for (int i = 0; i < 257;) {
    int l = get_bits(&r, 5);
    if (l < 0)
      return NULL;
    if (l) {
      len[i++] = (uint8_t)l;
      continue;
    }
    int run = get_bits(&r, 8);
    if (run <= 0 || i + run > 257)
      return NULL;
    i += run;
  }
  codes(len, code);
  uint8_t *out = NULL;
  size_t cap = 0;
  *n = 0;
  for (;;) {
    unsigned c = 0;
    int found = -1;
    for (int l = 1; l < 32 && found < 0; l++) {
      int bit = get_bit(&r);
      if (bit < 0) {
        free(out);
        return NULL;
      }
      c = c << 1 | (unsigned)bit;
      for (int i = 0; i < 257; i++)
        if (len[i] == l && code[i] == c) {
          found = i;
          break;
        }
    }
    if (*n == cap) {
      cap = cap ? 2 * cap : 32;
      uint8_t *more = realloc(out, cap);
      if (!more) {
        free(out);
        return NULL;
      }
      out = more;
    }
    if (found == 256) {
      out[*n] = 0;
      return out;
    }
    if (found < 0) {
      free(out);
      return NULL;
    }
    out[(*n)++] = (uint8_t)found;
  }
}
static bool archive_add(struct archive *a, const char *name, const char *text) {
  struct member *m = calloc(1, sizeof *m);
  if (!m)
    return false;
  m->name = strdup(name);
  m->plain = strlen(text);
  if (!m->name || !pack((const uint8_t *)text, m->plain, &m->packed)) {
    free(m->packed.data);
    free(m->name);
    free(m);
    return false;
  }
  struct member **at = &a->members;
  while (*at && strcmp((*at)->name, name) < 0)
    at = &(*at)->next;
  m->next = *at;
  *at = m;
  return true;
}
static void archive_show(const struct archive *a) {
  for (const struct member *m = a->members; m; m = m->next) {
    size_t n;
    uint8_t *text = unpack(&m->packed, &n);
    printf("%s: %zu bytes, %zu bits, %s\n", m->name, m->plain, m->packed.n,
           text && n == m->plain ? (char *)text : "broken");
    free(text);
  }
}
static void archive_free(struct archive *a) {
  for (struct member *m = a->members, *next; m; m = next) {
    next = m->next;
    free(m->packed.data);
    free(m->name);
    free(m);
  }
  a->members = NULL;
}

int main(void) {
  struct archive a = {0};
  archive_add(&a, "song", "row, row, row your boat, gently down the stream");
  archive_add(&a, "empty", "");
  archive_add(&a, "aaa", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaab");
  archive_add(&a, "pangram", "the quick brown fox jumps over the lazy dog");
  archive_show(&a);
  if (a.members)
    a.members->packed.n /= 2;
  archive_show(&a);
  archive_free(&a);
  return 0;
}
