// Records that a parser fills, pushed by value into tables; two of one
// table that are merged under a test that they are two.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct field {
  char *name;
  char *value;
};

struct entry {
  char *kind;
  char *key;
  struct field *fields;
  size_t count, capacity;
};

struct library {
  struct entry *entries;
  size_t count, capacity;
  char *error;
};

struct parser {
  const char *at;
  int line;
};

static void field_clear(struct field *f) {
  free(f->name);
  free(f->value);
  *f = (struct field){0};
}

static void entry_clear(struct entry *e) {
  for (size_t i = 0; i < e->count; i++)
    field_clear(&e->fields[i]);
  free(e->fields);
  free(e->kind);
  free(e->key);
  *e = (struct entry){0};
}

static bool entry_add(struct entry *e, struct field f) {
  if (e->count == e->capacity) {
    size_t capacity = e->capacity ? e->capacity * 2 : 4;
    struct field *fields = realloc(e->fields, capacity * sizeof *fields);
    if (!fields)
      return false;
    e->fields = fields;
    e->capacity = capacity;
  }
  e->fields[e->count++] = f;
  return true;
}

static bool library_add(struct library *l, struct entry e) {
  if (l->count == l->capacity) {
    size_t capacity = l->capacity ? l->capacity * 2 : 4;
    struct entry *entries = realloc(l->entries, capacity * sizeof *entries);
    if (!entries)
      return false;
    l->entries = entries;
    l->capacity = capacity;
  }
  l->entries[l->count++] = e;
  return true;
}

static void library_free(struct library *l) {
  for (size_t i = 0; i < l->count; i++)
    entry_clear(&l->entries[i]);
  free(l->entries);
  free(l->error);
  *l = (struct library){0};
}

static void skip(struct parser *p) {
  for (; isspace((unsigned char)*p->at); p->at++)
    if (*p->at == '\n')
      p->line++;
}

static bool accept(struct parser *p, char c) {
  skip(p);
  if (*p->at != c)
    return false;
  p->at++;
  return true;
}

static char *copy(const char *from, size_t length) {
  char *text = malloc(length + 1);
  if (!text)
    return NULL;
  memcpy(text, from, length);
  text[length] = '\0';
  return text;
}

static char *name(struct parser *p) {
  skip(p);
  const char *start = p->at;
  while (isalnum((unsigned char)*p->at) || *p->at == '-' || *p->at == '_' ||
         *p->at == ':')
    p->at++;
  return p->at == start ? NULL : copy(start, (size_t)(p->at - start));
}

static char *value(struct parser *p) {
  skip(p);
  if (*p->at != '{')
    return name(p);
  const char *start = ++p->at;
  int depth = 1;
  for (; *p->at; p->at++) {
    if (*p->at == '\n')
      p->line++;
    if (*p->at == '{')
      depth++;
    if (*p->at == '}' && --depth == 0)
      break;
  }
  if (!*p->at)
    return NULL;
  char *text = copy(start, (size_t)(p->at - start));
  p->at++;
  return text;
}

static bool parse_entry(struct parser *p, struct entry *out) {
  struct entry e = {0};
  e.kind = name(p);
  if (!e.kind || !accept(p, '{'))
    goto fail;
  e.key = name(p);
  if (!e.key)
    goto fail;
  while (accept(p, ',')) {
    struct field f = {0};
    f.name = name(p);
    if (!f.name)
      break;
    if (!accept(p, '=') || !(f.value = value(p))) {
      field_clear(&f);
      goto fail;
    }
    if (!entry_add(&e, f)) {
      field_clear(&f);
      goto fail;
    }
  }
  if (!accept(p, '}'))
    goto fail;
  *out = e;
  return true;
fail:
  entry_clear(&e);
  return false;
}

static struct library parse(const char *text) {
  struct library l = {0};
  struct parser p = {.at = text, .line = 1};
  while (skip(&p), *p.at) {
    struct entry e;
    if (*p.at != '@') {
      p.at++;
      continue;
    }
    p.at++;
    if (!parse_entry(&p, &e)) {
      char message[64];
      snprintf(message, sizeof message, "line %d: bad entry", p.line);
      free(l.error);
      l.error = strdup(message);
      while (*p.at && *p.at != '@')
        p.at++;
      continue;
    }
    if (!library_add(&l, e)) {
      entry_clear(&e);
      break;
    }
  }
  return l;
}

static const char *get(const struct entry *e, const char *name) {
  for (size_t i = 0; i < e->count; i++)
    if (strcmp(e->fields[i].name, name) == 0)
      return e->fields[i].value;
  return NULL;
}

static int by_year(const void *a, const void *b) {
  const struct entry *x = a, *y = b;
  const char *p = get(x, "year"), *q = get(y, "year");
  int order = strcmp(p ? p : "", q ? q : "");
  return order ? order : strcmp(x->key, y->key);
}

// Moves the fields that `into` lacks from `from`, and forgets the rest.
static void merge(struct entry *into, struct entry *from) {
  for (size_t i = 0; i < from->count; i++) {
    struct field *f = &from->fields[i];
    if (get(into, f->name))
      continue;
    if (entry_add(into, *f))
      *f = (struct field){0};
  }
  entry_clear(from);
}

static void deduplicate(struct library *l) {
  size_t kept = 0;
  for (size_t i = 0; i < l->count; i++) {
    size_t j = 0;
    while (j < kept && strcmp(l->entries[j].key, l->entries[i].key) != 0)
      j++;
    if (j < kept && j != i) {
      merge(&l->entries[j], &l->entries[i]);
    } else {
      if (kept != i) {
        l->entries[kept] = l->entries[i];
        l->entries[i] = (struct entry){0};
      }
      kept++;
    }
  }
  l->count = kept;
}

static void print(const struct entry *e) {
  const char *author = get(e, "author"), *title = get(e, "title"),
             *year = get(e, "year");
  printf("[%s] %s, \"%s\", %s (%s, %zu fields)\n", e->key,
         author ? author : "?", title ? title : "?", year ? year : "n.d.",
         e->kind, e->count);
}

int main(void) {
  struct library l =
      parse("% comment\n"
            "@book{knuth, author = {Donald Knuth}, title = {The {TeX}book}, "
            "year = 1984}\n"
            "@article{hoare, author = {C. A. R. Hoare}, title = "
            "{Communicating\nSequential Processes}, year = 1978,}\n"
            "@misc{broken, title = }\n"
            "@book{knuth, publisher = {Addison-Wesley}, year = 1986}\n"
            "@misc{web}\n");
  qsort(l.entries, l.count, sizeof *l.entries, by_year);
  for (size_t i = 0; i < l.count; i++)
    print(&l.entries[i]);
  if (l.error)
    printf("error: %s\n", l.error);
  deduplicate(&l);
  printf("--\n");
  for (size_t i = 0; i < l.count; i++)
    print(&l.entries[i]);
  library_free(&l);
  return 0;
}
