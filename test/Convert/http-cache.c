// An HTTP cache: entries in a hash table and in a list by use at once, lists of
// headers, a callback that says what is stale, and a budget of bytes.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct header {
  char *name, *value;
  struct header *next;
};

struct response {
  int status;
  struct header *headers;
  char *body;
  size_t length;
};

struct entry {
  char *url;
  struct response response;
  long expires;
  struct entry *chain;
  struct entry *newer, *older;
};

#define BUCKETS 8

struct cache {
  struct entry *buckets[BUCKETS];
  struct entry *newest, *oldest;
  size_t used, budget;
  int hits, misses, evicted;
};

static unsigned hash(const char *s) {
  unsigned h = 5381;
  while (*s)
    h = h * 33 + (unsigned char)*s++;
  return h % BUCKETS;
}

static void header_add(struct response *r, const char *name,
                       const char *value) {
  struct header *h = malloc(sizeof *h);
  if (!h)
    return;
  h->name = strdup(name);
  h->value = strdup(value);
  h->next = NULL;
  struct header **at = &r->headers;
  while (*at)
    at = &(*at)->next;
  *at = h;
}

static const char *header_get(const struct response *r, const char *name) {
  for (const struct header *h = r->headers; h; h = h->next)
    if (strcmp(h->name, name) == 0)
      return h->value;
  return NULL;
}

static void response_clear(struct response *r) {
  while (r->headers) {
    struct header *next = r->headers->next;
    free(r->headers->name);
    free(r->headers->value);
    free(r->headers);
    r->headers = next;
  }
  free(r->body);
  r->body = NULL;
  r->length = 0;
}

static void lru_remove(struct cache *c, struct entry *e) {
  if (e->newer)
    e->newer->older = e->older;
  else
    c->newest = e->older;
  if (e->older)
    e->older->newer = e->newer;
  else
    c->oldest = e->newer;
  e->newer = e->older = NULL;
}

static void lru_push(struct cache *c, struct entry *e) {
  e->older = c->newest;
  e->newer = NULL;
  if (c->newest)
    c->newest->newer = e;
  else
    c->oldest = e;
  c->newest = e;
}

static void drop(struct cache *c, struct entry *e) {
  struct entry **at = &c->buckets[hash(e->url)];
  while (*at != e)
    at = &(*at)->chain;
  *at = e->chain;
  lru_remove(c, e);
  c->used -= e->response.length;
  response_clear(&e->response);
  free(e->url);
  free(e);
}

static struct entry *find(struct cache *c, const char *url) {
  for (struct entry *e = c->buckets[hash(url)]; e; e = e->chain)
    if (strcmp(e->url, url) == 0)
      return e;
  return NULL;
}

static const struct response *get(struct cache *c, const char *url, long now) {
  struct entry *e = find(c, url);
  if (e && e->expires <= now) {
    drop(c, e);
    e = NULL;
  }
  if (!e) {
    c->misses++;
    return NULL;
  }
  c->hits++;
  lru_remove(c, e);
  lru_push(c, e);
  return &e->response;
}

static const struct response *put(struct cache *c, const char *url,
                                  struct response r, long expires) {
  struct entry *old = find(c, url);
  if (old)
    drop(c, old);
  while (c->oldest && c->used + r.length > c->budget) {
    drop(c, c->oldest);
    c->evicted++;
  }
  struct entry *e = calloc(1, sizeof *e);
  if (!e) {
    response_clear(&r);
    return NULL;
  }
  e->url = strdup(url);
  e->response = r;
  e->expires = expires;
  unsigned h = hash(url);
  e->chain = c->buckets[h];
  c->buckets[h] = e;
  lru_push(c, e);
  c->used += r.length;
  return &e->response;
}

static struct response fetch(const char *url, int size) {
  struct response r = {.status = strstr(url, "missing") ? 404 : 200};
  r.length = (size_t)size;
  r.body = malloc(r.length + 1);
  if (r.body) {
    memset(r.body, 'a' + size % 26, r.length);
    r.body[r.length] = '\0';
  }
  char text[24];
  snprintf(text, sizeof text, "%d", size);
  header_add(&r, "Content-Type", "text/plain");
  header_add(&r, "Content-Length", text);
  return r;
}

static void cache_clear(struct cache *c) {
  while (c->oldest)
    drop(c, c->oldest);
}

int main(void) {
  struct cache c = {.budget = 100};
  const char *urls[] = {"/a", "/b",       "/c", "/a", "/d",
                        "/b", "/missing", "/a", "/e", "/c"};
  long now = 0;
  for (size_t i = 0; i < sizeof urls / sizeof *urls; i++, now += 7) {
    const struct response *r = get(&c, urls[i], now);
    const char *how = "hit";
    if (!r) {
      how = "miss";
      r = put(&c, urls[i], fetch(urls[i], 20 + 5 * (int)(i % 4)), now + 30);
      if (!r)
        break;
    }
    const char *length = header_get(r, "Content-Length");
    printf("%3ld %-9s %-4s %d %s %.3s\n", now, urls[i], how, r->status,
           length ? length : "?", r->body ? r->body : "");
  }
  printf("%d hits, %d misses, %d evicted, %zu bytes:", c.hits, c.misses,
         c.evicted, c.used);
  for (const struct entry *e = c.newest; e; e = e->older)
    printf(" %s", e->url);
  printf("\n");
  cache_clear(&c);
  printf("%zu\n", c.used);
  return 0;
}
