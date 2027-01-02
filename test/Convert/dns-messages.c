// DNS messages: `put(b, r->u.a, 4)` lends a function that takes a `void *` the
// numbers of a tagged union (RFC 0054, amendment 56).
// RUN: %convert %s
// DNS messages: names with compression pointers, records of several types,
// built and parsed back, with malformed input refused.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { T_A = 1, T_NS = 2, T_CNAME = 5, T_MX = 15, T_TXT = 16 };
typedef struct record {
  char *name;
  uint16_t type;
  uint32_t ttl;
  union {
    uint8_t a[4];
    struct {
      uint16_t pref;
      char *host;
    } mx;
    char *host; // NS, CNAME
    struct {
      char *data;
      size_t len;
    } txt;
  } u;
  struct record *next;
} record;
typedef struct message {
  uint16_t id;
  record *answers;
  size_t count;
} message;
typedef struct buffer {
  uint8_t *data;
  size_t len, cap;
} buffer;
typedef struct seen {
  char *name;
  size_t at;
  struct seen *next;
} seen;

static bool put(buffer *b, const void *p, size_t n) {
  if (b->cap - b->len < n) {
    size_t cap = b->cap ? b->cap : 32;
    while (cap - b->len < n)
      cap *= 2;
    uint8_t *d = realloc(b->data, cap);
    if (!d)
      return false;
    b->data = d;
    b->cap = cap;
  }
  memcpy(b->data + b->len, p, n);
  b->len += n;
  return true;
}
static bool put16(buffer *b, unsigned v) {
  return put(b, (uint8_t[]){(uint8_t)(v >> 8), (uint8_t)v}, 2);
}
static bool put32(buffer *b, uint32_t v) {
  return put16(b, v >> 16) && put16(b, v & 0xffff);
}

static bool put_name(buffer *b, seen **names, const char *name) {
  while (*name) {
    for (const seen *s = *names; s; s = s->next)
      if (strcmp(s->name, name) == 0)
        return put16(b, 0xc000u | (unsigned)s->at);
    seen *s = malloc(sizeof *s);
    if (!s)
      return false;
    s->name = strdup(name);
    s->at = b->len;
    s->next = *names;
    *names = s;
    if (!s->name)
      return false;
    size_t n = strcspn(name, ".");
    if (n == 0 || n > 63)
      return false;
    uint8_t len = (uint8_t)n;
    if (!put(b, &len, 1) || !put(b, name, n))
      return false;
    name += n;
    if (*name == '.')
      name++;
  }
  return put(b, "", 1);
}
static bool encode(const message *m, buffer *b) {
  seen *names = NULL;
  bool ok = put16(b, m->id) && put16(b, 0x8180) && put16(b, 0) &&
            put16(b, (unsigned)m->count) && put32(b, 0);
  for (const record *r = m->answers; ok && r; r = r->next) {
    ok = put_name(b, &names, r->name) && put16(b, r->type) && put16(b, 1) &&
         put32(b, r->ttl);
    size_t length = b->len;
    ok = ok && put16(b, 0);
    switch (r->type) {
    case T_A:
      ok = ok && put(b, r->u.a, 4);
      break;
    case T_NS:
    case T_CNAME:
      ok = ok && put_name(b, &names, r->u.host);
      break;
    case T_MX:
      ok = ok && put16(b, r->u.mx.pref) && put_name(b, &names, r->u.mx.host);
      break;
    case T_TXT: {
      uint8_t n = (uint8_t)r->u.txt.len;
      ok = ok && put(b, &n, 1) && put(b, r->u.txt.data, n);
      break;
    }
    default:
      ok = false;
    }
    if (ok) {
      size_t n = b->len - length - 2;
      b->data[length] = (uint8_t)(n >> 8);
      b->data[length + 1] = (uint8_t)n;
    }
  }
  while (names) {
    seen *next = names->next;
    free(names->name);
    free(names);
    names = next;
  }
  return ok;
}

typedef struct cursor {
  const uint8_t *data;
  size_t len, at;
  bool bad;
} cursor;
static unsigned get16(cursor *c) {
  if (c->bad || c->len - c->at < 2) {
    c->bad = true;
    return 0;
  }
  unsigned v = (unsigned)c->data[c->at] << 8 | c->data[c->at + 1];
  c->at += 2;
  return v;
}
static uint32_t get32(cursor *c) {
  uint32_t hi = get16(c);
  return hi << 16 | get16(c);
}
static char *get_name(cursor *c) {
  char out[256];
  size_t n = 0, at = c->at, end = 0;
  int jumps = 0;
  while (!c->bad) {
    if (at >= c->len)
      break;
    unsigned len = c->data[at++];
    if (len == 0) {
      c->at = end ? end : at;
      if (n)
        n--;
      out[n] = '\0';
      return strdup(out);
    }
    if ((len & 0xc0) == 0xc0) {
      if (at >= c->len || ++jumps > 16)
        break;
      size_t to = (size_t)(len & 0x3f) << 8 | c->data[at++];
      if (!end)
        end = at;
      at = to;
      continue;
    }
    if (len > 63 || c->len - at < len || n + len + 1 >= sizeof out)
      break;
    memcpy(out + n, c->data + at, len);
    n += len;
    out[n++] = '.';
    at += len;
  }
  c->bad = true;
  return NULL;
}
static void record_free(record *r) {
  switch (r->type) {
  case T_NS:
  case T_CNAME:
    free(r->u.host);
    break;
  case T_MX:
    free(r->u.mx.host);
    break;
  case T_TXT:
    free(r->u.txt.data);
    break;
  default:
    break;
  }
  free(r->name);
  free(r);
}
static void message_free(message *m) {
  while (m->answers) {
    record *r = m->answers;
    m->answers = r->next;
    record_free(r);
  }
  m->count = 0;
}
static record *get_record(cursor *c) {
  record *r = calloc(1, sizeof *r);
  if (!r)
    return NULL;
  r->name = get_name(c);
  r->type = (uint16_t)get16(c);
  get16(c);
  r->ttl = get32(c);
  size_t len = get16(c);
  if (c->bad || c->len - c->at < len)
    goto bad;
  size_t end = c->at + len;
  switch (r->type) {
  case T_A:
    if (len != 4)
      goto bad;
    memcpy(r->u.a, c->data + c->at, 4);
    c->at += 4;
    break;
  case T_NS:
  case T_CNAME:
    r->u.host = get_name(c);
    break;
  case T_MX:
    r->u.mx.pref = (uint16_t)get16(c);
    r->u.mx.host = get_name(c);
    break;
  case T_TXT: {
    if (len == 0)
      goto bad;
    size_t n = c->data[c->at++];
    if (n + 1 > len)
      goto bad;
    r->u.txt.data = malloc(n + 1);
    if (!r->u.txt.data)
      goto bad;
    memcpy(r->u.txt.data, c->data + c->at, n);
    r->u.txt.data[n] = '\0';
    r->u.txt.len = n;
    c->at += n;
    break;
  }
  default:
    c->at = end;
    break;
  }
  if (!c->bad && c->at == end)
    return r;
bad:
  c->bad = true;
  record_free(r);
  return NULL;
}
static bool decode(const uint8_t *data, size_t len, message *m) {
  cursor c = {.data = data, .len = len};
  m->id = (uint16_t)get16(&c);
  get16(&c);
  get16(&c);
  unsigned count = get16(&c);
  get32(&c);
  record **tail = &m->answers;
  for (unsigned i = 0; i < count && !c.bad; i++) {
    record *r = get_record(&c);
    if (!r)
      break;
    *tail = r;
    tail = &r->next;
    m->count++;
  }
  if (!c.bad)
    return true;
  message_free(m);
  return false;
}
static record *answer(message *m, const char *name, uint16_t type) {
  record *r = calloc(1, sizeof *r);
  if (!r)
    return NULL;
  r->name = strdup(name);
  r->type = type;
  r->ttl = 300;
  record **at = &m->answers;
  while (*at)
    at = &(*at)->next;
  *at = r;
  m->count++;
  return r;
}
static void show(const message *m) {
  printf("id %u, %zu answers\n", m->id, m->count);
  for (const record *r = m->answers; r; r = r->next) {
    printf("  %s %u ", r->name, r->ttl);
    switch (r->type) {
    case T_A:
      printf("A %u.%u.%u.%u\n", r->u.a[0], r->u.a[1], r->u.a[2], r->u.a[3]);
      break;
    case T_NS:
      printf("NS %s\n", r->u.host);
      break;
    case T_CNAME:
      printf("CNAME %s\n", r->u.host);
      break;
    case T_MX:
      printf("MX %u %s\n", r->u.mx.pref, r->u.mx.host);
      break;
    case T_TXT:
      printf("TXT \"%s\" (%zu)\n", r->u.txt.data, r->u.txt.len);
      break;
    default:
      puts("?");
    }
  }
}

int main(void) {
  message m = {.id = 4711};
  record *r = answer(&m, "www.example.org", T_CNAME);
  if (r)
    r->u.host = strdup("example.org");
  r = answer(&m, "example.org", T_A);
  if (r)
    memcpy(r->u.a, (uint8_t[]){192, 0, 2, 7}, 4);
  r = answer(&m, "example.org", T_MX);
  if (r) {
    r->u.mx.pref = 10;
    r->u.mx.host = strdup("mail.example.org");
  }
  r = answer(&m, "example.org", T_TXT);
  if (r) {
    r->u.txt.data = strdup("v=spf1 -all");
    r->u.txt.len = strlen(r->u.txt.data);
  }
  r = answer(&m, "example.org", T_NS);
  if (r)
    r->u.host = strdup("ns1.example.org");
  buffer b = {0};
  if (!encode(&m, &b))
    return 1;
  message_free(&m);
  printf("%zu bytes\n", b.len);
  message back = {0};
  if (decode(b.data, b.len, &back))
    show(&back);
  message_free(&back);
  int refused = 0;
  for (size_t n = 0; n < b.len; n++) {
    message part = {0};
    if (decode(b.data, n, &part))
      message_free(&part);
    else
      refused++;
  }
  uint32_t seed = 1;
  int fine = 0;
  for (int i = 0; i < 2000; i++) {
    seed = seed * 1664525u + 1013904223u;
    size_t at = seed % b.len;
    uint8_t old = b.data[at];
    b.data[at] ^= (uint8_t)(seed >> 24);
    message part = {0};
    if (decode(b.data, b.len, &part)) {
      fine++;
      message_free(&part);
    }
    b.data[at] = old;
  }
  printf("refused %d of %zu, damaged but fine %d\n", refused, b.len, fine);
  free(b.data);
  return 0;
}
