// Configurations of sections and keys: they are read, merged, compared and
// written.
// RUN: %convert %s
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct entry {
  char *key, *value, *comment;
  struct entry *next;
} entry;
typedef struct section {
  char *name;
  entry *entries;
  struct section *next;
} section;
typedef struct config {
  section *sections;
  int errors;
} config;
static char *copy(const char *from, size_t n) {
  char *s = malloc(n + 1);
  if (!s) {
    perror("malloc");
    exit(1);
  }
  memcpy(s, from, n);
  s[n] = 0;
  return s;
}
static char *trimmed(const char *from, const char *to) {
  while (from < to && isspace((unsigned char)*from))
    from++;
  while (to > from && isspace((unsigned char)to[-1]))
    to--;
  return copy(from, (size_t)(to - from));
}
static section *section_named(config *c, const char *name, bool make) {
  section **at = &c->sections;
  while (*at) {
    if (strcmp((*at)->name, name) == 0)
      return *at;
    at = &(*at)->next;
  }
  if (!make)
    return NULL;
  section *s = calloc(1, sizeof *s);
  if (!s)
    exit(1);
  s->name = copy(name, strlen(name));
  return *at = s;
}
static entry *entry_named(const section *s, const char *key) {
  for (entry *e = s->entries; e; e = e->next)
    if (strcmp(e->key, key) == 0)
      return e;
  return NULL;
}
static void entry_free(entry *e) {
  free(e->key);
  free(e->value);
  free(e->comment);
  free(e);
}
static void set(section *s, char *key, char *value, char *comment) {
  entry *e = entry_named(s, key);
  if (e) {
    free(key);
    free(e->value);
    e->value = value;
    if (comment) {
      free(e->comment);
      e->comment = comment;
    }
    return;
  }
  e = calloc(1, sizeof *e);
  if (!e)
    exit(1);
  e->key = key;
  e->value = value;
  e->comment = comment;
  entry **end = &s->entries;
  while (*end)
    end = &(*end)->next;
  *end = e;
}
static config parse(const char *text) {
  config c = {0};
  section *now = NULL;
  char *comment = NULL;
  while (*text) {
    const char *end = strchr(text, '\n');
    if (!end)
      end = text + strlen(text);
    const char *p = text;
    while (p < end && isspace((unsigned char)*p))
      p++;
    if (p == end) {
      /* nothing */
    } else if (*p == '#') {
      free(comment);
      comment = trimmed(p + 1, end);
    } else if (*p == '[') {
      const char *close = memchr(p, ']', (size_t)(end - p));
      if (!close) {
        c.errors++;
      } else {
        char *name = trimmed(p + 1, close);
        now = section_named(&c, name, true);
        free(name);
      }
    } else {
      const char *eq = memchr(p, '=', (size_t)(end - p));
      if (!eq || !now) {
        c.errors++;
      } else {
        set(now, trimmed(p, eq), trimmed(eq + 1, end), comment);
        comment = NULL;
      }
    }
    text = *end ? end + 1 : end;
  }
  free(comment);
  return c;
}
static void section_free(section *s) {
  while (s->entries) {
    entry *e = s->entries;
    s->entries = e->next;
    entry_free(e);
  }
  free(s->name);
  free(s);
}
static void config_free(config *c) {
  for (section *s = c->sections, *next; s; s = next) {
    next = s->next;
    section_free(s);
  }
  c->sections = NULL;
}
static bool drop(config *c, const char *name, const char *key) {
  for (section **at = &c->sections; *at; at = &(*at)->next) {
    section *s = *at;
    if (strcmp(s->name, name) != 0)
      continue;
    if (!key) {
      *at = s->next;
      section_free(s);
      return true;
    }
    for (entry **e = &s->entries; *e; e = &(*e)->next)
      if (strcmp((*e)->key, key) == 0) {
        entry *gone = *e;
        *e = gone->next;
        entry_free(gone);
        return true;
      }
    return false;
  }
  return false;
}
static void merge(config *into, const config *from) {
  for (const section *s = from->sections; s; s = s->next) {
    section *to = section_named(into, s->name, true);
    for (const entry *e = s->entries; e; e = e->next)
      set(to, copy(e->key, strlen(e->key)), copy(e->value, strlen(e->value)),
          e->comment ? copy(e->comment, strlen(e->comment)) : NULL);
  }
}
static void write_config(const config *c, FILE *out) {
  for (const section *s = c->sections; s; s = s->next) {
    fprintf(out, "[%s]\n", s->name);
    for (const entry *e = s->entries; e; e = e->next) {
      if (e->comment)
        fprintf(out, "# %s\n", e->comment);
      fprintf(out, "%s = %s\n", e->key, e->value);
    }
  }
}
static int diff(config *a, config *b) {
  int n = 0;
  for (section *s = a->sections; s; s = s->next) {
    section *other = section_named(b, s->name, false);
    if (!other) {
      printf("- [%s]\n", s->name);
      n++;
      continue;
    }
    for (entry *e = s->entries; e; e = e->next) {
      const entry *o = entry_named(other, e->key);
      if (!o)
        printf("- %s.%s\n", s->name, e->key), n++;
      else if (strcmp(o->value, e->value) != 0)
        printf("~ %s.%s: %s -> %s\n", s->name, e->key, e->value, o->value), n++;
    }
    for (entry *e = other->entries; e; e = e->next)
      if (!entry_named(s, e->key))
        printf("+ %s.%s\n", s->name, e->key), n++;
  }
  for (section *s = b->sections; s; s = s->next)
    if (!section_named(a, s->name, false))
      printf("+ [%s]\n", s->name), n++;
  return n;
}
int main(void) {
  config a = parse("# main\n[net]\nhost = example.org\n# the "
                   "port\nport=80\n[log]\nlevel = 2\nfile=\n");
  config b = parse("[net]\nport = 8080\nproxy = none\n[cache]\nsize = 10 \nbad "
                   "line\n[broken\n");
  printf("errors %d %d\n", a.errors, b.errors);
  printf("changes %d\n", diff(&a, &b));
  merge(&a, &b);
  bool x = drop(&a, "log", "file");
  bool y = drop(&a, "log", "file");
  bool z = drop(&b, "cache", NULL);
  printf("%d %d %d\n", x, y, z);
  write_config(&a, stdout);
  printf("changes %d\n", diff(&a, &b));
  config_free(&a);
  config_free(&b);
  return 0;
}
