// What test/Guards/changes-paths.c shares with changes-paths-other.c.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
WEAVEC_SAFE_FILE
#define OUT __attribute__((noinline))
struct user {
  int id;
  int admin;
  char tag[8];
};
struct table {
  struct user *WEAVEC_OWNED current;
};
struct ctx {
  struct table *t;
};
struct app;
struct user *WEAVEC_OWNED make(int id, int admin);
void show(const char *what, int bad);
#define check(w, u) show(w, ((const struct user *)(u))->admin)
#define check_int(w, p) show(w, *(p))
#define check_char(w, p) show(w, *(p) == 'A')
void app_login(struct app *a);
void app_login_ref(struct app *a);
struct app *WEAVEC_OWNED app_new(struct table *WEAVEC_ESCAPES t);
void app_free(struct app *WEAVEC_OWNED a);
const struct user *app_user(const struct app *a WEAVEC_LIFETIMEBOUND);
struct table *app_table(struct app *WEAVEC_ESCAPES a);
void login(struct table *t);
void each(struct app *a, void (*visit)(void *ctx, int n), void *ctx);
