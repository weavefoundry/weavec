// RFC 0043: key and value pairs in a growing array, written as a C programmer would,
// with no annotation but the owners and the counts; it runs clean.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

/* A config with nested structs by value and an array of strings. */
struct strlist {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) v;
  size_t n, cap;
};
struct server {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL host;
  int port;
  struct strlist aliases;
};
struct config {
  struct server main_server;
  struct server *WEAVEC_OWNED backup;
  struct strlist includes;
};

void strlist_free(struct strlist *WEAVEC_DROPS l) {
  for (size_t i = 0; i < l->n; i++) {
    free(l->v[i]);
    l->v[i] = NULL;
  }
  free(l->v);
  l->v = NULL;
  l->n = l->cap = 0;
}

int strlist_add(struct strlist *l, const char *WEAVEC_NULL_TERMINATED s) {
  if (l->n == l->cap) {
    size_t cap = l->cap ? 2 * l->cap : 4;
    char *WEAVEC_OWNED *v = realloc(l->v, cap * sizeof *v);
    if (!v)
      return -1;
    l->v = v;
    l->cap = cap;
  }
  l->v[l->n] = strdup(s);
  if (!l->v[l->n])
    return -1;
  l->n++;
  return 0;
}

void server_clear(struct server *WEAVEC_DROPS s) {
  free(s->host);
  s->host = NULL;
  strlist_free(&s->aliases);
}

void config_free(struct config *WEAVEC_OWNED c) {
  if (c == NULL)
    return;
  server_clear(&c->main_server);
  if (c->backup != NULL)
    server_clear(c->backup);
  free(c->backup);
  strlist_free(&c->includes);
  free(c);
}

int server_set(struct server *s, const char *WEAVEC_NULL_TERMINATED host, int port) {
  char *h = strdup(host);
  if (!h)
    return -1;
  free(s->host);
  s->host = h;
  s->port = port;
  return 0;
}

struct config *WEAVEC_OWNED config_new(void) {
  struct config *c = calloc(1, sizeof *c);
  if (!c)
    return NULL;
  if (server_set(&c->main_server, "localhost", 80) < 0)
    goto fail;
  c->backup = calloc(1, sizeof *c->backup);
  if (!c->backup)
    goto fail;
  if (server_set(c->backup, "backup", 81) < 0)
    goto fail;
  if (strlist_add(&c->includes, "a.conf") < 0 ||
      strlist_add(&c->main_server.aliases, "www") < 0)
    goto fail;
  return c;
fail:
  config_free(c);
  return NULL;
}

void config_swap(struct config *c) {
  if (!c->backup)
    return;
  struct server tmp = c->main_server;
  c->main_server = *c->backup;
  *c->backup = tmp;
}

int main(void) {
  struct config *c = config_new();
  if (!c)
    return 1;
  config_swap(c);
  if (c->main_server.host)
    printf("%s:%d %zu\n", c->main_server.host, c->main_server.port, c->includes.n);
  config_free(c);
  return 0;
}
