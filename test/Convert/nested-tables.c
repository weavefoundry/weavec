// RFC 0043 amendments 270 and 271: a reader of nested tables, whose entries
// are added by a function that returns the place of the value,
// '*table_add(in, key, len) = v;'.
//
// RUN: %convert %s

/* A reader of a subset of TOML: tables, dotted keys, arrays, strings, numbers;
 * queries by path; a writer. */
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
  T_NONE,
  T_STRING,
  T_INT,
  T_FLOAT,
  T_BOOL,
  T_ARRAY,
  T_TABLE
} Kind;
typedef struct Value Value;
typedef struct {
  Value *items;
  size_t count, cap;
} Array;
typedef struct Entry {
  char *key;
  Value *value;
  struct Entry *next;
} Entry;
typedef struct {
  Entry *first, *last;
  size_t count;
} Table;
struct Value {
  Kind kind;
  union {
    char *string;
    long long integer;
    double number;
    bool truth;
    Array array;
    Table table;
  } as;
};
typedef struct {
  const char *text;
  size_t pos;
  int line;
  char error[128];
  bool failed;
} Reader;

static void *grow(void *p, size_t size) {
  void *q = realloc(p, size);
  if (!q) {
    fprintf(stderr, "out of memory\n");
    exit(1);
  }
  return q;
}
static char *copy_text(const char *s, size_t n) {
  char *p = grow(NULL, n + 1);
  memcpy(p, s, n);
  p[n] = '\0';
  return p;
}

static void value_clear(Value *v);
static void table_clear(Table *t) {
  for (Entry *e = t->first; e;) {
    Entry *next = e->next;
    free(e->key);
    value_clear(e->value);
    free(e->value);
    free(e);
    e = next;
  }
  t->first = t->last = NULL;
  t->count = 0;
}
static void value_clear(Value *v) {
  switch (v->kind) {
  case T_STRING:
    free(v->as.string);
    break;
  case T_ARRAY:
    for (size_t i = 0; i < v->as.array.count; i++)
      value_clear(&v->as.array.items[i]);
    free(v->as.array.items);
    break;
  case T_TABLE:
    table_clear(&v->as.table);
    break;
  default:
    break;
  }
  v->kind = T_NONE;
}
static Entry *table_find(Table *t, const char *key, size_t n) {
  for (Entry *e = t->first; e; e = e->next)
    if (strlen(e->key) == n && memcmp(e->key, key, n) == 0)
      return e;
  return NULL;
}
static Value *table_add(Table *t, const char *key, size_t n) {
  Entry *e = grow(NULL, sizeof *e);
  Value *v = grow(NULL, sizeof *v);
  memset(v, 0, sizeof *v);
  e->key = copy_text(key, n);
  e->value = v;
  e->next = NULL;
  if (t->last)
    t->last->next = e;
  else
    t->first = e;
  t->last = e;
  t->count++;
  return v;
}

static void fail(Reader *r, const char *format, ...) {
  if (r->failed)
    return;
  r->failed = true;
  int n = snprintf(r->error, sizeof r->error, "line %d: ", r->line);
  va_list args;
  va_start(args, format);
  vsnprintf(r->error + n, sizeof r->error - n, format, args);
  va_end(args);
}
static char peek(const Reader *r) { return r->text[r->pos]; }
static void blanks(Reader *r, bool lines) {
  for (;;) {
    char c = peek(r);
    if (c == '#') {
      while (peek(r) && peek(r) != '\n')
        r->pos++;
    } else if (c == ' ' || c == '\t' || (lines && c == '\n')) {
      if (c == '\n')
        r->line++;
      r->pos++;
    } else
      return;
  }
}
static char *read_quoted(Reader *r) {
  size_t cap = 16, len = 0;
  char *out = grow(NULL, cap);
  r->pos++;
  while (peek(r) != '"') {
    char c = peek(r);
    if (!c || c == '\n') {
      fail(r, "a string is not closed");
      free(out);
      return NULL;
    }
    r->pos++;
    if (c == '\\') {
      c = peek(r);
      if (c)
        r->pos++;
      switch (c) {
      case 'n':
        c = '\n';
        break;
      case 't':
        c = '\t';
        break;
      case '"':
      case '\\':
        break;
      default:
        fail(r, "unknown escape '\\%c'", c);
        free(out);
        return NULL;
      }
    }
    if (len + 1 == cap)
      out = grow(out, cap *= 2);
    out[len++] = c;
  }
  r->pos++;
  out[len] = '\0';
  return out;
}
static bool read_value(Reader *r, Value *v);
static bool read_array(Reader *r, Value *v) {
  Array a = {0};
  r->pos++;
  for (;;) {
    blanks(r, true);
    if (peek(r) == ']') {
      r->pos++;
      break;
    }
    if (a.count == a.cap) {
      a.cap = a.cap ? a.cap * 2 : 4;
      a.items = grow(a.items, a.cap * sizeof *a.items);
    }
    if (!read_value(r, &a.items[a.count]))
      goto bad;
    a.count++;
    blanks(r, true);
    if (peek(r) == ',')
      r->pos++;
    else if (peek(r) != ']') {
      fail(r, "expected ',' or ']'");
      goto bad;
    }
  }
  v->kind = T_ARRAY;
  v->as.array = a;
  return true;
bad:
  for (size_t i = 0; i < a.count; i++)
    value_clear(&a.items[i]);
  free(a.items);
  return false;
}
static bool read_value(Reader *r, Value *v) {
  memset(v, 0, sizeof *v);
  char c = peek(r);
  if (c == '"') {
    char *s = read_quoted(r);
    if (!s)
      return false;
    v->kind = T_STRING;
    v->as.string = s;
    return true;
  }
  if (c == '[')
    return read_array(r, v);
  if (strncmp(r->text + r->pos, "true", 4) == 0) {
    r->pos += 4;
    v->kind = T_BOOL;
    v->as.truth = true;
    return true;
  }
  if (strncmp(r->text + r->pos, "false", 5) == 0) {
    r->pos += 5;
    v->kind = T_BOOL;
    v->as.truth = false;
    return true;
  }
  if (isdigit((unsigned char)c) || c == '-' || c == '+') {
    char *end;
    long long i = strtoll(r->text + r->pos, &end, 10);
    if (*end == '.' || *end == 'e') {
      double d = strtod(r->text + r->pos, &end);
      v->kind = T_FLOAT;
      v->as.number = d;
    } else {
      v->kind = T_INT;
      v->as.integer = i;
    }
    if (end == r->text + r->pos) {
      fail(r, "bad number");
      return false;
    }
    r->pos = end - r->text;
    return true;
  }
  fail(r, "expected a value, not '%c'", c ? c : '$');
  return false;
}
static size_t read_key(Reader *r) {
  size_t n = 0;
  while (isalnum((unsigned char)r->text[r->pos + n]) ||
         strchr("-_", r->text[r->pos + n] ? r->text[r->pos + n] : ' '))
    n++;
  return n;
}

/* The table `name` in the table `in`, made if there is none. */
static Value *table_in(Reader *r, Value *in, const char *name, size_t n) {
  Entry *e = table_find(&in->as.table, name, n);
  Value *v = e ? e->value : table_add(&in->as.table, name, n);
  if (!e)
    v->kind = T_TABLE;
  if (v->kind != T_TABLE) {
    fail(r, "'%.*s' is no table", (int)n, name);
    return NULL;
  }
  return v;
}
/* The table that a dotted key names, made where it is missing; the last part is
 * left in *key. */
static Value *descend(Reader *r, Value *from, const char **key, size_t *len) {
  for (;;) {
    blanks(r, false);
    size_t n = read_key(r);
    if (!n) {
      fail(r, "expected a key");
      return NULL;
    }
    const char *name = r->text + r->pos;
    r->pos += n;
    blanks(r, false);
    if (peek(r) != '.') {
      *key = name;
      *len = n;
      return from;
    }
    r->pos++;
    from = table_in(r, from, name, n);
    if (!from)
      return NULL;
  }
}
static bool toml_read(const char *text, Value *root, char *error, size_t size) {
  Reader r = {.text = text, .line = 1};
  Value *current = root;
  for (blanks(&r, true); peek(&r) && !r.failed; blanks(&r, true)) {
    const char *key = NULL;
    size_t len = 0;
    if (peek(&r) == '[') {
      r.pos++;
      Value *in = descend(&r, root, &key, &len);
      if (!in)
        break;
      if (peek(&r) != ']') {
        fail(&r, "expected ']'");
        break;
      }
      r.pos++;
      current = table_in(&r, in, key, len);
      if (!current)
        break;
      continue;
    }
    Value *in = descend(&r, current, &key, &len);
    if (!in)
      break;
    if (peek(&r) != '=') {
      fail(&r, "expected '='");
      break;
    }
    r.pos++;
    blanks(&r, false);
    if (table_find(&in->as.table, key, len)) {
      fail(&r, "'%.*s' is there already", (int)len, key);
      break;
    }
    Value v;
    if (!read_value(&r, &v))
      break;
    *table_add(&in->as.table, key, len) = v;
    blanks(&r, false);
    if (peek(&r) && peek(&r) != '\n') {
      fail(&r, "expected the end of the line");
      break;
    }
  }
  if (r.failed) {
    snprintf(error, size, "%s", r.error);
    value_clear(root);
    return false;
  }
  return true;
}
static const Value *toml_get(Value *t, const char *path) {
  for (;;) {
    size_t n = strcspn(path, ".");
    if (t->kind != T_TABLE)
      return NULL;
    Entry *e = table_find(&t->as.table, path, n);
    if (!e)
      return NULL;
    if (!path[n])
      return e->value;
    t = e->value;
    path += n + 1;
  }
}
static void write_value(FILE *f, const Value *v) {
  switch (v->kind) {
  case T_STRING:
    fputc('"', f);
    for (const char *s = v->as.string; *s; s++) {
      if (*s == '\n')
        fputs("\\n", f);
      else {
        if (*s == '"' || *s == '\\')
          fputc('\\', f);
        fputc(*s, f);
      }
    }
    fputc('"', f);
    break;
  case T_INT:
    fprintf(f, "%lld", v->as.integer);
    break;
  case T_FLOAT:
    fprintf(f, "%g", v->as.number);
    break;
  case T_BOOL:
    fputs(v->as.truth ? "true" : "false", f);
    break;
  case T_ARRAY:
    fputc('[', f);
    for (size_t i = 0; i < v->as.array.count; i++) {
      if (i)
        fputs(", ", f);
      write_value(f, &v->as.array.items[i]);
    }
    fputc(']', f);
    break;
  default:
    break;
  }
}
static void write_table(FILE *f, const Table *t, const char *path) {
  for (const Entry *e = t->first; e; e = e->next)
    if (e->value->kind != T_TABLE) {
      fprintf(f, "%s = ", e->key);
      write_value(f, e->value);
      fputc('\n', f);
    }
  for (const Entry *e = t->first; e; e = e->next)
    if (e->value->kind == T_TABLE) {
      char name[256];
      snprintf(name, sizeof name, "%s%s%s", path, *path ? "." : "", e->key);
      fprintf(f, "[%s]\n", name);
      write_table(f, &e->value->as.table, name);
    }
}
int main(void) {
  static const char *const texts[] = {
      "title = \"A \\\"config\\\"\"\n[server]\nhost = \"example.org\" # "
      "where\nports = [80, 443, [1, 2.5]]\nlimits.rate = 1.5\nlimits.burst = "
      "20\n[server.tls]\non = true\ncert = \"a\\nb\"\n[owner]\nname = \"x\"\n",
      "a = 1\na = 2\n",
      "a = [1, \"two\", tru]\n",
      "a = \"open\n",
      "[a\n",
      "x.y = 1\nx.y.z = 2\n",
      "k = \"\\q\"\n"};
  for (size_t i = 0; i < sizeof texts / sizeof *texts; i++) {
    Value root = {.kind = T_TABLE};
    char error[128];
    if (!toml_read(texts[i], &root, error, sizeof error)) {
      printf("error: %s\n", error);
      continue;
    }
    write_table(stdout, &root.as.table, "");
    static const char *const paths[] = {"title", "server.limits.rate",
                                        "server.ports", "server.nothing",
                                        "title.x"};
    for (size_t k = 0; k < 5; k++) {
      const Value *v = toml_get(&root, paths[k]);
      printf("%s: ", paths[k]);
      if (v)
        write_value(stdout, v);
      else
        printf("-");
      putchar('\n');
    }
    value_clear(&root);
  }
  return 0;
}
