// A chat server: a membership is in a list of its room and in one of its
// user (RFC 0061 amendment 91).
// RUN: %convert %s
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct user user;
typedef struct room room;
typedef struct member {
  user *who;
  room *where;
  bool op;
  struct member *next_in_room;
  struct member *next_of_user;
} member;
struct user {
  char *nick;
  char **inbox;
  size_t n, cap;
  member *rooms;
  user *next;
};
struct room {
  char *name;
  char *topic;
  member *members;
  room *next;
};
typedef struct {
  user *users;
  room *rooms;
  int dropped;
} server;

static char *dup(const char *s) {
  size_t n = strlen(s) + 1;
  char *p = malloc(n);
  if (!p)
    abort();
  return memcpy(p, s, n);
}
static user *find_user(const server *s, const char *nick) {
  for (user *u = s->users; u; u = u->next)
    if (!strcmp(u->nick, nick))
      return u;
  return NULL;
}
static room *find_room(const server *s, const char *name) {
  for (room *r = s->rooms; r; r = r->next)
    if (!strcmp(r->name, name))
      return r;
  return NULL;
}
__attribute__((format(printf, 2, 3))) static void
tell(user *u, const char *format, ...) {
  char line[128];
  va_list args;
  va_start(args, format);
  vsnprintf(line, sizeof line, format, args);
  va_end(args);
  if (u->n == u->cap) {
    size_t cap = u->cap ? 2 * u->cap : 4;
    char **more = realloc(u->inbox, cap * sizeof *more);
    if (!more)
      abort();
    u->inbox = more;
    u->cap = cap;
  }
  u->inbox[u->n++] = dup(line);
}
static user *login(server *s, const char *nick) {
  if (find_user(s, nick))
    return NULL;
  user *u = calloc(1, sizeof *u);
  if (!u)
    abort();
  u->nick = dup(nick);
  u->next = s->users;
  s->users = u;
  return u;
}
static void broadcast(room *r, const user *except, const char *text) {
  for (member *m = r->members; m; m = m->next_in_room)
    if (m->who != except)
      tell(m->who, "[%s] %s", r->name, text);
}
static member *membership(const room *r, const user *u) {
  for (member *m = r->members; m; m = m->next_in_room)
    if (m->who == u)
      return m;
  return NULL;
}
static bool join(server *s, const char *nick, const char *name) {
  user *u = find_user(s, nick);
  if (!u)
    return false;
  room *r = find_room(s, name);
  bool first = !r;
  if (!r) {
    r = calloc(1, sizeof *r);
    if (!r)
      abort();
    r->name = dup(name);
    r->next = s->rooms;
    s->rooms = r;
  }
  if (membership(r, u))
    return false;
  member *m = calloc(1, sizeof *m);
  if (!m)
    abort();
  m->who = u;
  m->where = r;
  m->op = first;
  m->next_in_room = r->members;
  r->members = m;
  m->next_of_user = u->rooms;
  u->rooms = m;
  char line[64];
  snprintf(line, sizeof line, "%s joined", nick);
  broadcast(r, u, line);
  if (r->topic)
    tell(u, "topic of %s is %s", r->name, r->topic);
  return true;
}
static void unlink_from_room(room *r, member *m) {
  for (member **at = &r->members; *at; at = &(*at)->next_in_room)
    if (*at == m) {
      *at = m->next_in_room;
      return;
    }
}
static void unlink_from_user(user *u, member *m) {
  for (member **at = &u->rooms; *at; at = &(*at)->next_of_user)
    if (*at == m) {
      *at = m->next_of_user;
      return;
    }
}
static void close_if_empty(server *s, room *r) {
  if (r->members)
    return;
  for (room **at = &s->rooms; *at; at = &(*at)->next)
    if (*at == r) {
      *at = r->next;
      free(r->topic);
      free(r->name);
      free(r);
      s->dropped++;
      return;
    }
}
static bool part(server *s, const char *nick, const char *name) {
  user *u = find_user(s, nick);
  room *r = find_room(s, name);
  member *m = u && r ? membership(r, u) : NULL;
  if (!m)
    return false;
  unlink_from_room(r, m);
  unlink_from_user(u, m);
  bool op = m->op;
  free(m);
  if (op && r->members)
    r->members->op = true;
  char line[64];
  snprintf(line, sizeof line, "%s left", nick);
  broadcast(r, NULL, line);
  close_if_empty(s, r);
  return true;
}
static bool quit(server *s, const char *nick) {
  user *u = find_user(s, nick);
  if (!u)
    return false;
  while (u->rooms)
    part(s, nick, u->rooms->where->name);
  user **at = &s->users;
  while (*at != u)
    at = &(*at)->next;
  *at = u->next;
  for (size_t i = 0; i < u->n; i++)
    free(u->inbox[i]);
  free(u->inbox);
  free(u->nick);
  free(u);
  return true;
}
static bool set_topic(server *s, const char *nick, const char *name,
                      const char *topic) {
  user *u = find_user(s, nick);
  room *r = find_room(s, name);
  member *m = u && r ? membership(r, u) : NULL;
  if (!m || !m->op)
    return false;
  free(r->topic);
  r->topic = dup(topic);
  broadcast(r, NULL, topic);
  return true;
}
static void show(const server *s) {
  for (const room *r = s->rooms; r; r = r->next) {
    printf("%s (%s):", r->name, r->topic ? r->topic : "-");
    for (const member *m = r->members; m; m = m->next_in_room)
      printf(" %s%s", m->op ? "@" : "", m->who->nick);
    printf("\n");
  }
}
static void read_mail(user *u) {
  if (!u)
    return;
  for (size_t i = 0; i < u->n; i++) {
    printf("%s> %s\n", u->nick, u->inbox[i]);
    free(u->inbox[i]);
  }
  u->n = 0;
}
int main(void) {
  server s = {0};
  user *ann = login(&s, "ann");
  login(&s, "bob");
  login(&s, "cid");
  bool again = login(&s, "ann") != NULL;
  printf("%s again: %s\n", ann->nick, again ? "yes" : "no");
  join(&s, "ann", "#c");
  join(&s, "bob", "#c");
  join(&s, "bob", "#rust");
  join(&s, "cid", "#rust");
  bool allowed = set_topic(&s, "bob", "#c", "nope");
  printf("%d\n", allowed);
  set_topic(&s, "ann", "#c", "pointers");
  join(&s, "cid", "#c");
  show(&s);
  broadcast(find_room(&s, "#c"), ann, "hello");
  quit(&s, "ann");
  show(&s);
  part(&s, "bob", "#rust");
  part(&s, "cid", "#rust");
  show(&s);
  read_mail(find_user(&s, "bob"));
  read_mail(find_user(&s, "cid"));
  while (s.users) {
    char *nick = dup(s.users->nick);
    quit(&s, nick);
    free(nick);
  }
  printf("%d rooms closed, %s left\n", s.dropped, s.rooms ? "some" : "none");
  return 0;
}
