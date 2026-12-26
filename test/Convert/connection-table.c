// A list whose links are in a struct within each node, walked while nodes are
// taken out of it (RFC 0043, amendments 149 and 150).
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Links are kept together, away from what the program works with. */
struct session {
  char *user;
  int requests;
  int idle;
  struct {
    struct session *next;
    struct session *prev;
  } by_use;
};

struct table {
  struct session *newest;
  struct session *oldest;
  size_t count;
  int max_idle;
};

static struct table *table_new(int max_idle) {
  struct table *t = calloc(1, sizeof *t);
  if (t == NULL)
    abort();
  t->max_idle = max_idle;
  return t;
}

static void unlink_session(struct table *t, struct session *s) {
  if (s->by_use.prev != NULL)
    s->by_use.prev->by_use.next = s->by_use.next;
  else
    t->newest = s->by_use.next;
  if (s->by_use.next != NULL)
    s->by_use.next->by_use.prev = s->by_use.prev;
  else
    t->oldest = s->by_use.prev;
  s->by_use.next = NULL;
  s->by_use.prev = NULL;
}

static void push_session(struct table *t, struct session *s) {
  s->by_use.prev = NULL;
  s->by_use.next = t->newest;
  if (t->newest != NULL)
    t->newest->by_use.prev = s;
  else
    t->oldest = s;
  t->newest = s;
}

static void session_free(struct session *s) {
  free(s->user);
  free(s);
}

/* The session of `user`, made if there is none. */
static struct session *session_for(struct table *t, const char *user) {
  struct session *s;
  for (s = t->newest; s != NULL; s = s->by_use.next)
    if (strcmp(s->user, user) == 0)
      return s;
  s = calloc(1, sizeof *s);
  if (s == NULL)
    abort();
  s->user = strdup(user);
  if (s->user == NULL)
    abort();
  push_session(t, s);
  t->count++;
  return s;
}

static void request(struct table *t, const char *user) {
  struct session *s = session_for(t, user);
  s->requests++;
  s->idle = 0;
  unlink_session(t, s);
  push_session(t, s);
}

/* Drops the sessions that did nothing for too long. */
static size_t sweep(struct table *t) {
  size_t dropped = 0;
  struct session *s = t->newest;
  while (s != NULL) {
    struct session *next = s->by_use.next;
    if (++s->idle > t->max_idle) {
      unlink_session(t, s);
      session_free(s);
      t->count--;
      dropped++;
    }
    s = next;
  }
  return dropped;
}

static bool logout(struct table *t, const char *user) {
  for (struct session *s = t->newest; s != NULL; s = s->by_use.next)
    if (strcmp(s->user, user) == 0) {
      unlink_session(t, s);
      session_free(s);
      t->count--;
      return true;
    }
  return false;
}

static void print_table(const struct table *t) {
  printf("%zu:", t->count);
  for (const struct session *s = t->newest; s != NULL; s = s->by_use.next)
    printf(" %s=%d/%d", s->user, s->requests, s->idle);
  printf(" oldest %s\n", t->oldest != NULL ? t->oldest->user : "none");
}

static void table_free(struct table *t) {
  struct session *s = t->newest;
  while (s != NULL) {
    struct session *next = s->by_use.next;
    session_free(s);
    s = next;
  }
  free(t);
}

int main(void) {
  struct table *t = table_new(2);
  const char *users[] = {"ada", "bob", "cy", "ada", "dee", "cy", "ada"};
  for (size_t i = 0; i < sizeof users / sizeof users[0]; i++) {
    request(t, users[i]);
    if (i % 2 == 1)
      printf("dropped %zu\n", sweep(t));
    print_table(t);
  }
  printf("%d %d\n", logout(t, "cy"), logout(t, "zed"));
  print_table(t);
  while (t->count > 0) {
    printf("dropped %zu\n", sweep(t));
    print_table(t);
  }
  request(t, "eve");
  print_table(t);
  table_free(t);
  return 0;
}
