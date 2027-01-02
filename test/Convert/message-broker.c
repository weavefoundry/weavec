// A tree of topics that is pruned where a function says that one is empty
// (RFC 0043, amendment 354)
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct message {
  int refs;
  char *topic, *payload;
};
struct queued {
  struct message *m;
  struct queued *next;
};
struct client {
  char name[16];
  struct queued *head, *tail;
  int queued, limit, dropped;
  struct client *next;
};
struct subscription {
  struct client *client;
  struct subscription *next;
};
struct topic {
  char *part;
  struct topic *children, *next;
  struct subscription *subs;
  struct message *retained;
};
struct broker {
  struct topic *root;
  struct client *clients;
  int messages;
};

static void die(const char *what) {
  fprintf(stderr, "%s\n", what);
  exit(1);
}
static char *dup_part(const char *s, size_t n) {
  char *p = malloc(n + 1);
  if (!p)
    die("memory");
  memcpy(p, s, n);
  p[n] = 0;
  return p;
}

static struct message *message_new(struct broker *b, const char *topic,
                                   const char *payload) {
  struct message *m = malloc(sizeof *m);
  if (!m)
    die("memory");
  m->refs = 1;
  m->topic = dup_part(topic, strlen(topic));
  m->payload = dup_part(payload, strlen(payload));
  b->messages++;
  return m;
}
static struct message *message_ref(struct message *m) {
  m->refs++;
  return m;
}
static void message_unref(struct broker *b, struct message *m) {
  if (!m || --m->refs > 0)
    return;
  free(m->topic);
  free(m->payload);
  free(m);
  b->messages--;
}

static struct topic *topic_find(struct topic *from, const char *path,
                                bool create) {
  while (*path) {
    size_t n = strcspn(path, "/");
    struct topic *t;
    for (t = from->children; t; t = t->next)
      if (strlen(t->part) == n && memcmp(t->part, path, n) == 0)
        break;
    if (!t) {
      if (!create)
        return NULL;
      t = calloc(1, sizeof *t);
      if (!t)
        die("memory");
      t->part = dup_part(path, n);
      t->next = from->children;
      from->children = t;
    }
    from = t;
    path += n;
    if (*path == '/')
      path++;
  }
  return from;
}

static bool enqueue(struct client *c, struct message *m) {
  if (c->queued == c->limit) {
    c->dropped++;
    return false;
  }
  struct queued *q = malloc(sizeof *q);
  if (!q)
    die("memory");
  q->m = message_ref(m);
  q->next = NULL;
  if (c->tail)
    c->tail->next = q;
  else
    c->head = q;
  c->tail = q;
  c->queued++;
  return true;
}
static int drain(struct broker *b, struct client *c, int most) {
  int n = 0;
  while (c->head && n < most) {
    struct queued *q = c->head;
    c->head = q->next;
    if (!c->head)
      c->tail = NULL;
    printf("  %s <- %s: %s\n", c->name, q->m->topic, q->m->payload);
    message_unref(b, q->m);
    free(q);
    c->queued--;
    n++;
  }
  return n;
}

static struct client *client_new(struct broker *b, const char *name,
                                 int limit) {
  struct client *c = calloc(1, sizeof *c);
  if (!c)
    die("memory");
  snprintf(c->name, sizeof c->name, "%s", name);
  c->limit = limit;
  c->next = b->clients;
  b->clients = c;
  return c;
}
static void send_retained(const struct topic *t, struct client *c) {
  for (; t; t = t->next) {
    if (t->retained)
      enqueue(c, t->retained);
    send_retained(t->children, c);
  }
}
static void subscribe(struct broker *b, struct client *c, const char *path) {
  struct topic *t = topic_find(b->root, path, true);
  for (struct subscription *s = t->subs; s; s = s->next)
    if (s->client == c)
      return;
  struct subscription *s = malloc(sizeof *s);
  if (!s)
    die("memory");
  s->client = c;
  s->next = t->subs;
  t->subs = s;
  if (t->retained)
    enqueue(c, t->retained);
  if (strcmp(path, "#") == 0)
    send_retained(b->root->children, c);
}
static int drop_subs(struct topic *t, const struct client *c) {
  int n = 0;
  for (struct subscription **at = &t->subs; *at;) {
    struct subscription *s = *at;
    if (s->client == c) {
      *at = s->next;
      free(s);
      n++;
    } else {
      at = &s->next;
    }
  }
  for (struct topic *k = t->children; k; k = k->next)
    n += drop_subs(k, c);
  return n;
}
static bool topic_empty(const struct topic *t) {
  return !t->children && !t->subs && !t->retained;
}
static int prune(struct topic *t) {
  int n = 0;
  struct topic **at = &t->children;
  while (*at) {
    struct topic *k = *at;
    n += prune(k);
    if (topic_empty(k)) {
      *at = k->next;
      free(k->part);
      free(k);
      n++;
    } else {
      at = &k->next;
    }
  }
  return n;
}
static void client_free(struct broker *b, struct client *c) {
  while (c->head) {
    struct queued *q = c->head;
    c->head = q->next;
    message_unref(b, q->m);
    free(q);
  }
  free(c);
}
static struct client *client_find(const struct broker *b, const char *name) {
  struct client *c = b->clients;
  while (c && strcmp(c->name, name) != 0)
    c = c->next;
  return c;
}
static void disconnect(struct broker *b, const char *name) {
  struct client *c = client_find(b, name);
  if (!c)
    return;
  printf("%s leaves, %d subscriptions", c->name, drop_subs(b->root, c));
  struct client **at = &b->clients;
  while (*at != c)
    at = &(*at)->next;
  *at = c->next;
  c->next = NULL;
  client_free(b, c);
  printf(", %d topics\n", prune(b->root));
}

static int deliver(const struct topic *t, const char *path, struct message *m) {
  int n = 0;
  if (!*path) {
    for (const struct subscription *s = t->subs; s; s = s->next)
      n += enqueue(s->client, m);
    return n;
  }
  size_t k = strcspn(path, "/");
  const char *rest = path[k] ? path + k + 1 : path + k;
  for (const struct topic *c = t->children; c; c = c->next) {
    if (strcmp(c->part, "#") == 0)
      n += deliver(c, "", m);
    else if (strcmp(c->part, "+") == 0 ||
             (strlen(c->part) == k && memcmp(c->part, path, k) == 0))
      n += deliver(c, rest, m);
  }
  return n;
}
static int publish(struct broker *b, const char *topic, const char *payload,
                   bool retain) {
  struct message *m = message_new(b, topic, payload);
  int n = deliver(b->root, topic, m);
  if (retain) {
    struct topic *t = topic_find(b->root, topic, true);
    message_unref(b, t->retained);
    t->retained = *payload ? message_ref(m) : NULL;
  }
  message_unref(b, m);
  return n;
}

static void topics_free(struct broker *b, struct topic *t) {
  while (t) {
    struct topic *next = t->next;
    topics_free(b, t->children);
    while (t->subs) {
      struct subscription *s = t->subs;
      t->subs = s->next;
      free(s);
    }
    message_unref(b, t->retained);
    free(t->part);
    free(t);
    t = next;
  }
}

int main(void) {
  struct broker b = {.root = calloc(1, sizeof(struct topic))};
  if (!b.root)
    die("memory");
  struct client *all = client_new(&b, "all", 4),
                *kitchen = client_new(&b, "kitchen", 10);
  subscribe(&b, all, "#");
  subscribe(&b, kitchen, "home/kitchen/+");
  subscribe(&b, kitchen, "home/+/light");
  printf("%d\n", publish(&b, "home/kitchen/light", "on", true));
  printf("%d\n", publish(&b, "home/hall/light", "off", false));
  printf("%d\n", publish(&b, "garden/pump", "3", true));
  printf("messages %d\n", b.messages);
  drain(&b, kitchen, 2);
  printf("%d\n", publish(&b, "home/kitchen/oven", "220", false));
  printf("%d\n", publish(&b, "home/kitchen/light", "dim", true));
  drain(&b, all, 10);
  printf("dropped %d, messages %d\n", all->dropped, b.messages);
  struct client *late = client_new(&b, "late", 2);
  subscribe(&b, late, "home/kitchen/light");
  subscribe(&b, late, "#");
  drain(&b, late, 1);
  disconnect(&b, "kitchen");
  publish(&b, "garden/pump", "", true);
  disconnect(&b, "late");
  printf("messages %d\n", b.messages);
  disconnect(&b, "all");
  topics_free(&b, b.root);
  b.root = NULL;
  while (b.clients) {
    struct client *c = b.clients;
    b.clients = c->next;
    c->next = NULL;
    client_free(&b, c);
  }
  printf("messages %d, clients %s\n", b.messages, b.clients ? "left" : "none");
  return 0;
}
