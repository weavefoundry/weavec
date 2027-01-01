// RFC 0064 amendment 15: a value that is a number or a share of a string,
// as jq's are: helpers count one more and one less, and the copy is lent
// its argument.
// RUN: %convert %s
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum kind { K_NULL, K_NUM, K_STR };
struct rc {
  int count;
};
typedef struct {
  unsigned char kind;
  union {
    struct rc *ptr;
    double number;
  } u;
} val;
enum kind val_kind(val v);
val val_num(double d);
val val_str(const char *s);
val val_copy(val v);
void val_free(val v);
size_t val_len(val v);       /* consumes */
const char *val_text(val v); /* borrows */
struct str {
  struct rc refcnt;
  size_t len;
  char data[];
};
static void rc_inc(struct rc *c) { c->count++; }
static int rc_dec(struct rc *c) {
  c->count--;
  return c->count == 0;
}
enum kind val_kind(val v) { return v.kind; }
val val_num(double d) {
  val v = {.kind = K_NUM};
  v.u.number = d;
  return v;
}
val val_str(const char *s) {
  size_t n = strlen(s);
  struct str *p = malloc(sizeof *p + n + 1);
  if (!p)
    abort();
  p->refcnt.count = 1;
  p->len = n;
  memcpy(p->data, s, n + 1);
  val v = {.kind = K_STR};
  v.u.ptr = &p->refcnt;
  return v;
}
val val_copy(val v) {
  if (v.kind == K_STR)
    rc_inc(v.u.ptr);
  return v;
}
void val_free(val v) {
  if (v.kind == K_STR) {
    if (rc_dec(v.u.ptr))
      free((struct str *)v.u.ptr);
  }
}
static struct str *str_of(val v) { return (struct str *)v.u.ptr; }
size_t val_len(val v) {
  size_t n = str_of(v)->len;
  val_free(v);
  return n;
}
const char *val_text(val v) { return str_of(v)->data; }
static val pick(val a, val b) {
  if (val_len(val_copy(a)) > val_len(val_copy(b))) {
    val_free(b);
    return a;
  }
  val_free(a);
  return b;
}
int main(void) {
  val a = val_str("hello"), b = val_str("worlds");
  val c = pick(val_copy(a), val_copy(b));
  printf("%s\n", val_text(c));
  val_free(a);
  val_free(b);
  val_free(c);
  return 0;
}
