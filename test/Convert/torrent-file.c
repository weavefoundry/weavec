// Bencode, a union with a tag whose dictionary is walked from an
// initializer (RFC 0061, amendment 100)
// RUN: %convert %s
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { INT, STR, LIST, DICT } kind;
typedef struct value value;
struct value {
  kind kind;
  union {
    int64_t number;
    struct {
      char *bytes;
      size_t len;
    } str;
    struct {
      value **items;
      size_t n, cap;
    } list;
    struct pair *first;
  } u;
};
struct pair {
  char *key;
  value *val;
  struct pair *next;
};
typedef struct {
  const char *at, *end;
  const char *error;
} reader;

static void value_free(value *v) {
  if (!v)
    return;
  switch (v->kind) {
  case INT:
    break;
  case STR:
    free(v->u.str.bytes);
    break;
  case LIST:
    for (size_t i = 0; i < v->u.list.n; i++)
      value_free(v->u.list.items[i]);
    free(v->u.list.items);
    break;
  case DICT:
    for (struct pair *p = v->u.first; p;) {
      struct pair *next = p->next;
      free(p->key);
      value_free(p->val);
      free(p);
      p = next;
    }
    break;
  }
  free(v);
}

static value *value_new(kind k) {
  value *v = calloc(1, sizeof *v);
  if (v)
    v->kind = k;
  return v;
}
static value *new_string(const char *s, size_t n) {
  value *v = value_new(STR);
  if (!v)
    return NULL;
  v->u.str.bytes = malloc(n + 1);
  if (!v->u.str.bytes) {
    free(v);
    return NULL;
  }
  memcpy(v->u.str.bytes, s, n);
  v->u.str.bytes[n] = '\0';
  v->u.str.len = n;
  return v;
}
static value *new_int(int64_t n) {
  value *v = value_new(INT);
  if (v)
    v->u.number = n;
  return v;
}
static bool list_push(value *list, value *item) {
  if (!item)
    return false;
  if (list->u.list.n == list->u.list.cap) {
    size_t cap = list->u.list.cap ? 2 * list->u.list.cap : 4;
    value **items = realloc(list->u.list.items, cap * sizeof *items);
    if (!items) {
      value_free(item);
      return false;
    }
    list->u.list.items = items;
    list->u.list.cap = cap;
  }
  list->u.list.items[list->u.list.n++] = item;
  return true;
}
/* Keeps the keys sorted; a key that is there gets the new value. */
static bool pairs_set(struct pair **at, const char *key, value *val) {
  int order = 1;
  while (*at && (order = strcmp((*at)->key, key)) < 0)
    at = &(*at)->next;
  if (!val) {
    if (*at && order == 0) {
      struct pair *gone = *at;
      *at = gone->next;
      free(gone->key);
      value_free(gone->val);
      free(gone);
    }
    return true;
  }
  if (*at && order == 0) {
    value_free((*at)->val);
    (*at)->val = val;
    return true;
  }
  struct pair *p = malloc(sizeof *p);
  char *copy = strdup(key);
  if (!p || !copy) {
    free(p);
    free(copy);
    value_free(val);
    return false;
  }
  p->key = copy;
  p->val = val;
  p->next = *at;
  *at = p;
  return true;
}
static bool dict_set(value *dict, const char *key, value *val) {
  if (dict->kind != DICT) {
    value_free(val);
    return false;
  }
  return pairs_set(&dict->u.first, key, val);
}
static value *dict_get(const value *dict, const char *key) {
  if (!dict || dict->kind != DICT)
    return NULL;
  for (struct pair *p = dict->u.first; p; p = p->next)
    if (strcmp(p->key, key) == 0)
      return p->val;
  return NULL;
}
static value *lookup(value *v, const char *path) {
  while (v && *path) {
    char part[32];
    size_t n = strcspn(path, "/");
    if (n >= sizeof part)
      return NULL;
    memcpy(part, path, n);
    part[n] = '\0';
    if (v->kind == LIST) {
      size_t i = strtoul(part, NULL, 10);
      v = i < v->u.list.n ? v->u.list.items[i] : NULL;
    } else {
      v = dict_get(v, part);
    }
    path += n;
    path += *path == '/';
  }
  return v;
}

static bool fail(reader *r, const char *why) {
  if (!r->error)
    r->error = why;
  return false;
}
static bool read_length(reader *r, size_t *out) {
  size_t n = 0;
  const char *from = r->at;
  while (r->at < r->end && *r->at >= '0' && *r->at <= '9') {
    n = n * 10 + (size_t)(*r->at++ - '0');
    if (n > (size_t)(r->end - from))
      return fail(r, "length");
  }
  if (r->at == from || r->at == r->end || *r->at != ':')
    return fail(r, "string");
  r->at++;
  if (n > (size_t)(r->end - r->at))
    return fail(r, "short string");
  *out = n;
  return true;
}
static value *decode(reader *r, int depth) {
  if (r->at == r->end || depth > 50) {
    fail(r, depth > 50 ? "too deep" : "end");
    return NULL;
  }
  char c = *r->at;
  if (c == 'i') {
    char *end;
    errno = 0;
    long long n = strtoll(r->at + 1, &end, 10);
    if (errno || end == r->at + 1 || end >= r->end || *end != 'e') {
      fail(r, "number");
      return NULL;
    }
    r->at = end + 1;
    return new_int(n);
  }
  if (c == 'l') {
    value *list = value_new(LIST);
    r->at++;
    while (list && r->at < r->end && *r->at != 'e')
      if (!list_push(list, decode(r, depth + 1)))
        goto bad_list;
    if (r->at == r->end) {
      fail(r, "list");
      goto bad_list;
    }
    r->at++;
    return list;
  bad_list:
    value_free(list);
    return NULL;
  }
  if (c == 'd') {
    value *dict = value_new(DICT);
    if (!dict)
      return NULL;
    r->at++;
    while (r->at < r->end && *r->at != 'e') {
      size_t n;
      if (!read_length(r, &n)) {
        value_free(dict);
        return NULL;
      }
      char *key = malloc(n + 1);
      if (!key) {
        value_free(dict);
        return NULL;
      }
      memcpy(key, r->at, n);
      key[n] = '\0';
      r->at += n;
      value *v = decode(r, depth + 1);
      bool ok = v && dict_set(dict, key, v);
      free(key);
      if (!ok) {
        value_free(dict);
        return NULL;
      }
    }
    if (r->at == r->end) {
      fail(r, "dictionary");
      value_free(dict);
      return NULL;
    }
    r->at++;
    return dict;
  }
  size_t n;
  if (!read_length(r, &n))
    return NULL;
  value *s = new_string(r->at, n);
  r->at += n;
  return s;
}

struct out {
  char *buf;
  size_t len, cap;
};
static void put(struct out *o, const char *s, size_t n) {
  if (o->len + n + 1 > o->cap) {
    o->cap = (o->len + n + 1) * 2;
    o->buf = realloc(o->buf, o->cap);
    if (!o->buf)
      exit(1);
  }
  memcpy(o->buf + o->len, s, n);
  o->len += n;
  o->buf[o->len] = '\0';
}
static void put_string(struct out *o, const char *s, size_t n) {
  char head[24];
  int k = snprintf(head, sizeof head, "%zu:", n);
  put(o, head, (size_t)k);
  put(o, s, n);
}
static void encode(struct out *o, const value *v) {
  char number[32];
  switch (v->kind) {
  case INT:
    put(o, number,
        (size_t)snprintf(number, sizeof number, "i%" PRId64 "e", v->u.number));
    break;
  case STR:
    put_string(o, v->u.str.bytes, v->u.str.len);
    break;
  case LIST:
    put(o, "l", 1);
    for (size_t i = 0; i < v->u.list.n; i++)
      encode(o, v->u.list.items[i]);
    put(o, "e", 1);
    break;
  case DICT:
    put(o, "d", 1);
    for (const struct pair *p = v->u.first; p; p = p->next) {
      put_string(o, p->key, strlen(p->key));
      encode(o, p->val);
    }
    put(o, "e", 1);
    break;
  }
}
static value *value_copy(const value *v) {
  struct out o = {0};
  encode(&o, v);
  reader r = {o.buf, o.buf + o.len, NULL};
  value *copy = decode(&r, 0);
  free(o.buf);
  return copy;
}

int main(void) {
  static const char torrent[] =
      "d8:announce10:tracker:804:infod5:filesld6:lengthi12e4:pathl1:a1:beed6:"
      "lengthi30e4:pathl1:ceee"
      "12:piece lengthi16e6:pieces9:abcdefghie3:numi-7ee";
  reader r = {torrent, torrent + sizeof torrent - 1, NULL};
  value *t = decode(&r, 0);
  if (!t) {
    printf("error: %s\n", r.error);
    return 1;
  }
  int64_t total = 0;
  const value *files = lookup(t, "info/files");
  for (size_t i = 0; files && i < files->u.list.n; i++) {
    const value *len = dict_get(files->u.list.items[i], "length");
    if (len && len->kind == INT)
      total += len->u.number;
  }
  printf("total %" PRId64 "\n", total);
  const value *name = lookup(t, "info/files/0/path/1");
  printf("%s %s\n", name ? name->u.str.bytes : "-",
         lookup(t, "info/files/7") ? "there" : "none");
  value *info = lookup(t, "info");
  dict_set(info, "private", new_int(1));
  dict_set(info, "files", NULL);
  dict_set(info, "pieces", new_string("xyz", 3));
  value *copy = value_copy(info);
  dict_set(t, "backup", copy);
  dict_set(lookup(t, "info"), "private", new_int(2));
  struct out o = {0};
  encode(&o, t);
  printf("%s\n", o.buf);
  free(o.buf);
  value_free(t);
  static const char *const bad[] = {
      "",        "i12",         "l1:ai3e",
      "d1:a",    "d1:ai1e1:be", "9:short",
      "lli1eee", "i1x",         "99999999999999999999:"};
  for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
    reader b = {bad[i], bad[i] + strlen(bad[i]), NULL};
    value *v = decode(&b, 0);
    printf("%s%s", v ? "ok" : b.error,
           i + 1 < sizeof bad / sizeof *bad ? ", " : "\n");
    value_free(v);
  }
  return 0;
}
