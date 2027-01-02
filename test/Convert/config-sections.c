// A configuration file: sections and entries in lists with a pointer to the
// last link, a string buffer, interpolation.
// RUN: %convert %s
/* A config file reader with sections, includes and interpolation, in the style
 * of small daemons. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
struct entry {
  char *key;
  char *value;
  int line;
  struct entry *next;
};
struct section {
  char *name;
  struct entry *head, **tail;
  struct section *next;
};
struct config {
  struct section *sections;
  int errors;
};
struct strbuf {
  char *s;
  size_t len, cap;
};
static void sb_putn(struct strbuf *sb, const char *s, size_t n) {
  if (sb->len + n + 1 > sb->cap) {
    size_t cap = sb->cap ? sb->cap : 16;
    while (cap < sb->len + n + 1)
      cap *= 2;
    char *p = realloc(sb->s, cap);
    if (!p)
      abort();
    sb->s = p;
    sb->cap = cap;
  }
  memcpy(sb->s + sb->len, s, n);
  sb->len += n;
  sb->s[sb->len] = '\0';
}
static char *sb_take(struct strbuf *sb) {
  char *s = sb->s;
  if (!s) {
    s = calloc(1, 1);
    if (!s)
      abort();
  }
  sb->s = NULL;
  sb->len = sb->cap = 0;
  return s;
}
static char *trim(char *s) {
  while (isspace((unsigned char)*s))
    s++;
  size_t n = strlen(s);
  while (n > 0 && isspace((unsigned char)s[n - 1]))
    n--;
  s[n] = '\0';
  return s;
}
static struct section *section_get(struct config *c, const char *name) {
  struct section **at = &c->sections;
  for (; *at; at = &(*at)->next)
    if (strcmp((*at)->name, name) == 0)
      return *at;
  struct section *s = calloc(1, sizeof *s);
  if (!s || !(s->name = strdup(name)))
    abort();
  s->tail = &s->head;
  *at = s;
  return s;
}
static const char *config_get(const struct config *c, const char *section,
                              const char *key) {
  const char *found = NULL;
  for (const struct section *s = c->sections; s; s = s->next)
    if (!strcmp(s->name, section))
      for (const struct entry *e = s->head; e; e = e->next)
        if (!strcmp(e->key, key))
          found = e->value;
  return found;
}
static char *expand(struct config *c, const char *section, const char *text,
                    int line) {
  struct strbuf out = {0};
  const char *p = text;
  while (*p) {
    const char *dollar = strstr(p, "${");
    if (!dollar) {
      sb_putn(&out, p, strlen(p));
      break;
    }
    sb_putn(&out, p, (size_t)(dollar - p));
    const char *end = strchr(dollar, '}');
    if (!end) {
      fprintf(stdout, "%d: missing }\n", line);
      c->errors++;
      break;
    }
    char name[64];
    size_t n = (size_t)(end - dollar) - 2;
    if (n >= sizeof name)
      n = sizeof name - 1;
    memcpy(name, dollar + 2, n);
    name[n] = '\0';
    char *dot = strchr(name, '.');
    const char *value;
    if (dot) {
      *dot = '\0';
      value = config_get(c, name, dot + 1);
    } else
      value = config_get(c, section, name);
    if (value)
      sb_putn(&out, value, strlen(value));
    else {
      printf("%d: nothing named %s\n", line, name);
      c->errors++;
    }
    p = end + 1;
  }
  return sb_take(&out);
}
static void config_line(struct config *c, struct section **current, char *text,
                        int line) {
  char *hash = strchr(text, '#');
  if (hash)
    *hash = '\0';
  char *s = trim(text);
  if (!*s)
    return;
  if (*s == '[') {
    char *end = strchr(s, ']');
    if (!end) {
      printf("%d: missing ]\n", line);
      c->errors++;
      return;
    }
    *end = '\0';
    *current = section_get(c, trim(s + 1));
    return;
  }
  char *eq = strchr(s, '=');
  if (!eq) {
    printf("%d: expected key = value\n", line);
    c->errors++;
    return;
  }
  *eq = '\0';
  struct entry *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  e->key = strdup(trim(s));
  if (!e->key)
    abort();
  e->value = expand(c, (*current)->name, trim(eq + 1), line);
  e->line = line;
  *(*current)->tail = e;
  (*current)->tail = &e->next;
}
static void config_read(struct config *c, FILE *in) {
  struct section *current = section_get(c, "");
  char *line = NULL;
  size_t cap = 0;
  for (int n = 1; getline(&line, &cap, in) != -1; n++)
    config_line(c, &current, line, n);
  free(line);
}
static void config_free(struct config *c) {
  struct section *s = c->sections;
  while (s) {
    struct section *next = s->next;
    for (struct entry *e = s->head, *n; e; e = n) {
      n = e->next;
      free(e->key);
      free(e->value);
      free(e);
    }
    free(s->name);
    free(s);
    s = next;
  }
  memset(c, 0, sizeof *c);
}
static int by_name(const void *a, const void *b) {
  const struct entry *const *x = a, *const *y = b;
  int d = strcmp((*x)->key, (*y)->key);
  return d ? d : (*x)->line - (*y)->line;
}
static void config_dump(const struct config *c) {
  for (const struct section *s = c->sections; s; s = s->next) {
    size_t n = 0, i = 0;
    for (const struct entry *e = s->head; e; e = e->next)
      n++;
    const struct entry **all = malloc((n ? n : 1) * sizeof *all);
    if (!all)
      abort();
    for (const struct entry *e = s->head; e; e = e->next)
      all[i++] = e;
    qsort(all, n, sizeof *all, by_name);
    printf("[%s]\n", s->name);
    for (i = 0; i < n; i++)
      printf("  %s = '%s' (%d)\n", all[i]->key, all[i]->value, all[i]->line);
    free(all);
  }
}
int main(void) {
  static const char *const lines[] = {"root = /srv  # where\n",
                                      "\n",
                                      "[ web ]\n",
                                      "port=80\n",
                                      "dir = ${.root}/www\n",
                                      "log = ${dir}/log ${missing}\n",
                                      "[db]\n",
                                      "url = db://host:${web.port}/x\n",
                                      "broken\n",
                                      "[web]\n",
                                      "port = 8080\n",
                                      "again = ${port}${dir\n"};
  FILE *f = tmpfile();
  if (!f)
    return 1;
  for (size_t i = 0; i < ARRAY_LEN(lines); i++)
    fputs(lines[i], f);
  rewind(f);
  struct config c = {0};
  config_read(&c, f);
  fclose(f);
  config_dump(&c);
  const char *port = config_get(&c, "web", "port");
  printf("port %d, %d errors\n", port ? atoi(port) : -1, c.errors);
  config_free(&c);
  return 0;
}
