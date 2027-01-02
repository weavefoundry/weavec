// RFC 0062: one function for each path by which what a function borrows can be
// released without a rule that ends the borrow. Each reads its own block, zeroed,
// and never the object ("BAD") that was allocated after it.
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=bounds -I%S/Inputs %s %S/Inputs/changes-paths-other.c -o %t
// RUN: %t | FileCheck %s --implicit-check-not=BAD
// RUN: %weavec_cc -O2 -fweavec-safe -I%S/Inputs %s %S/Inputs/changes-paths-other.c -o %t
// RUN: %t | FileCheck %s --implicit-check-not=BAD
// CHECK-COUNT-27: {{^}}ok
#include "changes-paths.h"
#define CUR(c) ((c)->t->current)
OUT static void t_ref(const struct ctx *c, struct table *t) {
  const struct user *u = CUR(c);
  if (!u)
    return;
  login(t);
  check("ref", u);
}
OUT static void t_int(const struct ctx *c, struct table *t) {
  if (!CUR(c))
    return;
  const int *p = &CUR(c)->admin;
  login(t);
  check_int("int", p);
}
OUT static void t_char(const struct ctx *c, struct table *t) {
  if (!CUR(c))
    return;
  const char *p = CUR(c)->tag;
  login(t);
  check_char("char", p);
}
OUT static void t_void(const struct ctx *c, struct table *t) {
  const void *p = CUR(c);
  if (!p)
    return;
  login(t);
  check("void", p);
}
OUT static void t_opaque(const struct ctx *c, struct app *a) {
  const struct user *u = CUR(c);
  if (!u)
    return;
  app_login(a);
  check("opaque", u);
}
OUT static void t_opaque_ref(const struct ctx *c, struct app *a) {
  const struct user *u = CUR(c);
  if (!u)
    return;
  app_login_ref(a);
  check("opaque_ref", u);
}
OUT static void t_getter(struct app *a, struct table *t) {
  const struct user *u = app_user(a);
  if (!u)
    return;
  login(t);
  check("getter", u);
}
struct bag {
  struct table *WEAVEC_OWNED inner;
  struct user *WEAVEC_OWNED stash;
};
struct bctx {
  struct bag *b;
};
OUT static void drop(struct bag *b) {
  if (b->inner) {
    free(b->inner->current);
    free(b->inner);
    b->inner = NULL;
  }
  free(b->stash);
  b->stash = NULL;
  b->stash = make(3, 1);
}
OUT static void t_deep(const struct bctx *c, struct bag *b) {
  if (!c->b->inner)
    return;
  const struct user *u = c->b->inner->current;
  if (!u)
    return;
  drop(b);
  check("deep", u);
}
OUT static void move_out(struct bag *b) {
  free(b->stash);
  b->stash = b->inner->current;
  b->inner->current = NULL;
}
OUT static void end_stash(struct bag *b) {
  free(b->stash);
  b->stash = NULL;
  b->stash = make(3, 1);
}
OUT static void t_moved(const struct bctx *c, struct bag *b) {
  if (!c->b->inner)
    return;
  const struct user *u = c->b->inner->current;
  if (!u)
    return;
  move_out(b);
  end_stash(b);
  check("moved", u);
}
OUT static void cb_login(void *ctx, int n) {
  struct table *t = ctx;
  login(t);
}
OUT static void t_callback(const struct ctx *c, struct app *a,
                           struct table *t) {
  const struct user *u = CUR(c);
  if (!u)
    return;
  each(a, cb_login, t);
  check("callback", u);
}
static struct table g;
OUT static void g_login(void) {
  login(&g);
}
OUT static int cmp(const void *a, const void *b) {
  g_login();
  return *(const int *)a - *(const int *)b;
}
OUT static void t_global(const struct ctx *c) {
  const struct user *u = CUR(c);
  if (!u)
    return;
  g_login();
  check("global", u);
}
OUT static void t_qsort(const struct ctx *c) {
  int v[2] = {2, 1};
  const struct user *u = CUR(c);
  if (!u)
    return;
  qsort(v, 2, sizeof v[0], cmp);
  check("qsort", u);
}
OUT static void g_param(const struct user *u) {
  g_login();
  check("g_param", u);
}
OUT static void t_ptr(const struct ctx *c, struct table *t,
                      void (*f)(struct table *)) {
  const struct user *u = CUR(c);
  if (!u)
    return;
  f(t);
  check("ptr", u);
}
OUT static int two(const struct user *u, int n) {
  check("operand", u);
  return n;
}
OUT static int login1(struct table *t) {
  login(t);
  return 1;
}
OUT static void t_operand(const struct ctx *c, struct table *t) {
  if (CUR(c))
    two(CUR(c), login1(t));
}
OUT static void t_loop(const struct ctx *c, struct table *t) {
  const struct user *u = CUR(c);
  if (!u)
    return;
  for (int i = 0; i < 2; i++) {
    if (i)
      check("loop", u);
    login(t);
  }
}
struct vec {
  struct user *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) v;
  int cap;
};
struct vctx {
  struct vec *v;
};
OUT static void grow(struct vec *v) {
  int cap = v->cap * 2;
  struct user *n = calloc((size_t)cap, sizeof *n);
  if (!n)
    abort();
  for (int i = 0; i < v->cap; i++)
    n[i] = v->v[i];
  free(v->v);
  v->v = n;
  v->cap = cap;
}
OUT static void fill(struct vec *v) {
  grow(v);
  struct user *n = calloc(2, sizeof *n);
  if (!n)
    abort();
  n[0].admin = n[1].admin = 1;
  free(v->v);
  v->v = n;
  v->cap = 2;
}
OUT static void t_vec(const struct vctx *c, struct vec *v) {
  const struct user *u = &c->v->v[0];
  fill(v);
  check("vec", u);
}
OUT static void grow2(struct vec *v) {
  struct user *n = realloc(v->v, 64 * sizeof *n);
  if (!n)
    abort();
  int was = v->cap;
  v->v = n;
  v->cap = 64;
  for (int i = was; i < 64; i++)
    n[i] = (struct user){.admin = 1};
  struct user *o = calloc(2, sizeof *o);
  if (!o)
    abort();
  o[0].admin = o[1].admin = 1;
  free(v->v);
  v->v = o;
  v->cap = 2;
}
OUT static void t_realloc(const struct vctx *c, struct vec *v) {
  const struct user *u = &c->v->v[0];
  grow2(v);
  check("realloc", u);
}
OUT static void rec(const struct ctx *c, struct table *t, int n) {
  const struct user *u = CUR(c);
  if (n == 0) {
    login(t);
    return;
  }
  if (!u)
    return;
  rec(c, t, n - 1);
  check("rec", u);
}
OUT static struct user *wash(const struct table *t) {
  return t->current;
}
OUT static void t_wash(const struct ctx *c, struct table *t) {
  struct user *u = wash(c->t);
  if (!u)
    return;
  login(t);
  check("wash", u);
}
struct pair {
  const struct user *u;
  int n;
};
OUT static void by_value(struct pair p, struct table *t) {
  login(t);
  check("by_value", p.u);
}
OUT static void t_value(const struct ctx *c, struct table *t) {
  if (!CUR(c))
    return;
  by_value((struct pair){CUR(c), 1}, t);
}
OUT static struct pair get_pair(const struct ctx *c) {
  return (struct pair){CUR(c), 1};
}
OUT static void t_pair(const struct ctx *c, struct table *t) {
  struct pair p = get_pair(c);
  if (!p.u)
    return;
  login(t);
  check("pair", p.u);
}
OUT static void t_step(const struct vctx *c, struct vec *v) {
  const struct user *u = c->v->v;
  const struct user *e = u;
  e++;
  fill(v);
  check("step", e);
}
OUT static void t_swap(struct ctx *c, struct table *a, struct table *b) {
  const struct user *u = CUR(c);
  if (!u)
    return;
  struct user *x = a->current;
  a->current = b->current;
  b->current = x;
  login(b);
  check("swap", u);
}
static struct user *WEAVEC_OWNED g_kept;
OUT static void g_steal(struct table *t) {
  free(g_kept);
  g_kept = t->current;
  t->current = NULL;
}
OUT static void g_drop(void) {
  free(g_kept);
  g_kept = NULL;
  g_kept = make(9, 1);
}
OUT static void t_steal(const struct ctx *c, struct table *t) {
  const struct user *u = CUR(c);
  if (!u)
    return;
  g_steal(t);
  g_drop();
  check("steal", u);
}
OUT static struct user *WEAVEC_OWNED take(struct table *t) {
  struct user *u = t->current;
  t->current = NULL;
  return u;
}
OUT static void t_take(const struct ctx *c, struct table *t) {
  const struct user *u = CUR(c);
  if (!u)
    return;
  struct user *x = take(t);
  free(x);
  t->current = make(4, 1);
  check("take", u);
}
#define T(call)                                                                \
  do {                                                                         \
    free(t.current);                                                           \
    t.current = make(1, 0);                                                    \
    call;                                                                      \
  } while (0)
int main(void) {
  struct table t = {make(1, 0)};
  struct ctx c = {&t};
  T(t_ref(&c, &t));
  T(t_int(&c, &t));
  T(t_char(&c, &t));
  T(t_void(&c, &t));
  {
    struct app *a = app_new(&t);
    struct ctx ca = {app_table(a)};
    t_opaque(&ca, a);
    T(t_opaque_ref(&c, a));
    app_free(a);
  }
  {
    struct app *a = app_new(&t);
    t_getter(a, app_table(a));
    app_free(a);
  }
  {
    struct app *a = app_new(&t);
    T(t_callback(&c, a, &t));
    app_free(a);
  }
  {
    struct bag b = {malloc(sizeof *b.inner), NULL};
    if (!b.inner)
      exit(1);
    b.inner->current = make(1, 0);
    struct bctx bc = {&b};
    t_deep(&bc, &b);
    free(b.stash);
    if (b.inner) {
      free(b.inner->current);
      free(b.inner);
    }
  }
  {
    struct bag b = {malloc(sizeof *b.inner), NULL};
    if (!b.inner)
      exit(1);
    b.inner->current = make(1, 0);
    struct bctx bc = {&b};
    t_moved(&bc, &b);
    free(b.stash);
    if (b.inner) {
      free(b.inner->current);
      free(b.inner);
    }
  }
  {
    struct ctx gc = {&g};
    g.current = make(1, 0);
    t_global(&gc);
    free(g.current);
    g.current = make(1, 0);
    t_qsort(&gc);
    free(g.current);
    g.current = make(1, 0);
    if (g.current)
      g_param(g.current);
  }
  T(t_ptr(&c, &t, login));
  T(t_operand(&c, &t));
  T(t_loop(&c, &t));
  T(rec(&c, &t, 2));
  T(t_wash(&c, &t));
  T(t_value(&c, &t));
  T(t_pair(&c, &t));
  T(t_steal(&c, &t));
  T(t_take(&c, &t));
  {
    struct table b = {make(5, 0)};
    T(t_swap(&c, &t, &b));
    free(b.current);
  }
  {
    struct vec v = {calloc(2, sizeof *v.v), 2};
    if (!v.v)
      exit(1);
    struct vctx vc = {&v};
    t_vec(&vc, &v);
    free(v.v);
  }
  {
    struct vec v = {calloc(2, sizeof *v.v), 2};
    if (!v.v)
      exit(1);
    struct vctx vc = {&v};
    t_step(&vc, &v);
    free(v.v);
  }
  {
    struct vec v = {calloc(2, sizeof *v.v), 2};
    if (!v.v)
      exit(1);
    struct vctx vc = {&v};
    t_realloc(&vc, &v);
    free(v.v);
  }
  free(t.current);
  return 0;
}
