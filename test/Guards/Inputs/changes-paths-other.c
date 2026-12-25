// The other unit of test/Guards/changes-paths.c: it alone defines `struct app`.
#include "changes-paths.h"
struct app {
  struct table own;
  struct table *ref;
};
struct user *WEAVEC_OWNED make(int id, int admin) {
  struct user *u = calloc(1, sizeof *u);
  if (!u)
    abort();
  u->id = id;
  u->admin = admin;
  strcpy(u->tag, admin ? "ADMIN" : "user");
  return u;
}
void show(const char *what, int bad) {
  printf("%s %s\n", bad ? "BAD" : "ok", what);
}
void login(struct table *t) {
  free(t->current);
  t->current = NULL;
  t->current = make(2, 1);
}
void app_login(struct app *a) {
  login(&a->own);
}
void app_login_ref(struct app *a) {
  login(a->ref);
}
struct app *WEAVEC_OWNED app_new(struct table *WEAVEC_ESCAPES t) {
  struct app *a = calloc(1, sizeof *a);
  if (!a)
    abort();
  a->own.current = make(1, 0);
  a->ref = t;
  return a;
}
void app_free(struct app *WEAVEC_OWNED a) {
  free(a->own.current);
  free(a);
}
const struct user *app_user(const struct app *a) {
  return a->own.current;
}
struct table *app_table(struct app *WEAVEC_ESCAPES a) {
  return &a->own;
}
void each(struct app *a, void (*visit)(void *ctx, int n), void *ctx) {
  for (int i = 0; i < 1; i++)
    visit(ctx, i);
}
