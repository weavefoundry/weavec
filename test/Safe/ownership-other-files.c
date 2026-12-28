// RFC 0043, amendment 167: what a function of another file may release through
// an argument is what the argument's type owns: a borrow of an object that no
// such block may hold is there after the call, and may be passed beside it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stddef.h>
#include <stdlib.h>
#include <weavec.h>

struct symbol {
  struct symbol *WEAVEC_OWNED next;
  int id;
};
struct table {
  struct symbol **WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) slots;
  size_t capacity;
};
struct heap {
  struct symbol *WEAVEC_OWNED all;
  struct table table;
};
void table_add(struct table *t, struct symbol *WEAVEC_ESCAPES s);
void heap_sweep(struct heap *h);
struct symbol *heap_last(struct heap *h WEAVEC_LIFETIMEBOUND);

static struct symbol *symbol_new(struct heap *h, int id) {
  struct symbol *s = calloc(1, sizeof *s);
  if (s == NULL)
    abort();
  s->id = id;
  s->next = h->all;
  h->all = s;
  return s;
}
struct symbol *intern(struct heap *h WEAVEC_LIFETIMEBOUND, int id) {
  struct symbol *s = symbol_new(h, id);
  table_add(&h->table, s);
  return s;
}
int swept(struct heap *h) {
  struct symbol *s = heap_last(h);
  heap_sweep(h);
  return s->id; // expected-error {{'s' was taken from 'h' before the call to 'heap_sweep'}}
}

struct user {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
  int age;
};
struct users {
  struct user *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) all;
  size_t count;
};
struct log {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) text;
  size_t capacity;
  struct log *WEAVEC_OWNED older;
};
struct hidden;
struct app {
  struct users users;
  struct log log;
  struct hidden *WEAVEC_OWNED hidden;
};
struct user *user_find(struct app *a WEAVEC_LIFETIMEBOUND, int id);
void log_user(struct log *l, struct user *u);
void log_line(struct log *l);
void users_grow(struct users *u);
struct user *WEAVEC_OWNED log_take(struct log *l);
void app_step(struct app *a);
void hidden_step(struct hidden *h);

int logged(struct app *a) {
  struct user *u = user_find(a, 1);
  log_user(&a->log, u);
  return u->age;
}
int logged_by_pointer(struct app *a, void (*log)(struct log *l)) {
  struct user *u = user_find(a, 1);
  log(&a->log);
  return u->age;
}
int grown(struct app *a) {
  struct user *u = user_find(a, 1);
  users_grow(&a->users);
  return u->age; // expected-error {{'u' was taken from 'a->users' before the call to 'users_grow'}}
}
// A log's blocks are characters, as the name is.
char named(struct app *a) {
  struct user *u = user_find(a, 1);
  const char *WEAVEC_NULL_TERMINATED name = u->name;
  log_line(&a->log);
  return name != NULL ? name[0] : 0; // expected-error {{'name' was taken from 'a->log' before the call to 'log_line'}}
}
// It gives back a user, which it had from somewhere.
int taken(struct app *a) {
  struct user *u = user_find(a, 1);
  struct user *v = log_take(&a->log);
  int age = u->age; // expected-error {{'u' was taken from 'a->log' before the call to 'log_take'}}
  if (v != NULL)
    free(v->name);
  free(v);
  return age;
}
// Amendment 168: what it owns is not known.
int stepped(struct app *a) {
  struct user *u = user_find(a, 1);
  hidden_step(a->hidden);
  return u->age; // expected-error {{'u' was taken from 'a->hidden' before the call to 'hidden_step'}}
}
int from_hidden(struct hidden *h) {
  struct user *hidden_user(struct hidden *of WEAVEC_LIFETIMEBOUND, int id);
  struct user *u = hidden_user(h, 1);
  hidden_step(h);
  return u->age; // expected-error {{'u' was taken from 'h' before the call to 'hidden_step'}}
}
int only_reads(struct hidden *h) {
  struct user *hidden_user(struct hidden *of WEAVEC_LIFETIMEBOUND, int id);
  int hidden_size(const struct hidden *of);
  struct user *u = hidden_user(h, 1);
  return hidden_size(h) + u->age;
}
// Another pointer to it finds null there; a pointer to the name does not
// (amendment 208).
void user_drop(struct user *WEAVEC_DROPS u);
int dropped(struct app *a) {
  struct user *u = user_find(a, 1);
  if (a->users.count == 0)
    return 0;
  user_drop(&a->users.all[0]);
  return u->name != NULL;
}
int dropped_name(struct app *a) {
  struct user *u = user_find(a, 1);
  if (a->users.count == 0)
    return 0;
  const char *name = u->name;
  user_drop(&a->users.all[0]);
  return name != NULL ? name[0] : 0; // expected-error {{before the call to 'user_drop'}}
}
void both(struct app *a) {
  struct user *u = user_find(a, 1);
  void users_log(struct users *all, struct user *one);
  users_log(&a->users, u); // expected-error {{'u' and '&a->users' overlap, and 'users_log' may change owners through argument 1}}
}
