// RFC 0069 amendment 6: what a function keeps may be a part of what a local
// struct of it holds (`{.p = word.p + 1}`), which is of what the struct was
// given, as the whole struct is.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <weavec.h>
struct str { const char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(len) p; size_t len; };
struct header { struct str name, value; };
struct params { struct header at[4]; int count; };
static bool cut(struct str *rest, char at, struct str *out) {
  size_t i = 0;
  while (i < rest->len && rest->p[i] != at) i++;
  *out = (struct str){.p = rest->p, .len = i};
  size_t skip = i < rest->len ? i + 1 : i;
  *rest = (struct str){.p = rest->p + skip, .len = rest->len - skip};
  return true;
}
static void m1(const char *WEAVEC_NULL_TERMINATED s, struct params *p) { p->at[0].name = (struct str){.p = s, .len = strlen(s)}; }
static void m2(const char *WEAVEC_NULL_TERMINATED s, struct params *p) { struct str a = {.p = s, .len = strlen(s)}; p->at[0].name = a; }
static void m3(const char *WEAVEC_NULL_TERMINATED s, struct params *p) { struct str a = {.p = s, .len = strlen(s)}; p->at[0].name = (struct str){.p = a.p + 1, .len = a.len - 1}; }
static void m4(const char *WEAVEC_NULL_TERMINATED s, struct params *p) { struct str a = {.p = s, .len = strlen(s)}, b; cut(&a, '/', &b); p->at[0].name = b; }
static void m5(const char *WEAVEC_NULL_TERMINATED s, struct params *p) { struct str a = {.p = s, .len = strlen(s)}, b; cut(&a, '/', &b); p->at[0].name = (struct str){.p = b.p + 1, .len = b.len - 1}; }
static void m6(struct str a, struct params *p) { struct str b; cut(&a, '/', &b); p->at[0].name = b; }
static void m7(struct str a, struct params *p) { struct str b; cut(&a, '/', &b); p->at[0].name = (struct str){.p = b.p + 1, .len = b.len - 1}; }
static void m8(struct str a, struct params *p) { struct str b; cut(&a, '/', &b); p->at[0] = (struct header){.name = (struct str){.p = b.p + 1, .len = b.len - 1}, .value = b}; }
static void m9(struct str a, struct str c, struct params *p) { struct str b, d; cut(&a, '/', &b); cut(&c, '/', &d); p->at[0] = (struct header){.name = (struct str){.p = b.p + 1, .len = b.len - 1}, .value = d}; }
static void m10(struct str a, struct str c, struct params *p) { struct str b, d; cut(&a, '/', &b); cut(&c, '/', &d); p->at[0] = (struct header){.name = b, .value = d}; }
static void m11(struct str a, struct str c, struct params *p) { p->at[0] = (struct header){.name = a, .value = c}; }
static void m12(struct str a, const char *WEAVEC_NULL_TERMINATED s, struct params *p) { p->at[0] = (struct header){.name = a, .value = {.p = s, .len = strlen(s)}}; }
static void m13(struct str a, const char *WEAVEC_NULL_TERMINATED s, struct params *p) { struct str c = {.p = s, .len = strlen(s)}; p->at[0] = (struct header){.name = a, .value = c}; }
struct holder { struct str s; };
static struct str global;
// expected-error@+1 {{'b' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be stored where it outlives the call [weavec-safe:escape]}}
static void n1(struct params *p) { char buf[8] = "abc"; struct str b = {.p = buf, .len = 3}; p->at[0].name = (struct str){.p = b.p + 1, .len = 2}; }
static void n2(struct params *p, struct holder *h, struct holder *k) { struct str b = h->s; if (p->count) b = k->s; p->at[0].name = (struct str){.p = b.p + 1, .len = b.len - 1}; }
// expected-error@+1 {{'b' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be stored where it outlives the call [weavec-safe:escape]}}
static void n3(struct params *p, const struct holder *h) { struct str b = h->s; char buf[4] = "ab"; if (p->count) b = (struct str){.p = buf, .len = 2}; p->at[0].name = (struct str){.p = b.p + 1, .len = b.len - 1}; }
void n4(struct params *p, const char *WEAVEC_NULL_TERMINATED s) { struct str b = {.p = s, .len = strlen(s)}; p->at[0].name = (struct str){.p = b.p + 1, .len = b.len - 1}; }
void n5(struct params *p, const char *WEAVEC_KEPT_BY(p) WEAVEC_NULL_TERMINATED s) { struct str b = {.p = s, .len = strlen(s)}; p->at[0].name = (struct str){.p = b.p + 1, .len = b.len - 1}; }
// expected-error@+1 {{'p.at[...].name.p' points to 'buf', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
static int c1(void) { struct params p = {0}; { char buf[8] = "abc"; m3(buf, &p); } return p.at[0].name.p[0]; }
static void c2(struct params *q) { char buf[8] = "abc"; m3(buf, q); }
// expected-error@+1 {{'s' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be passed to 'm7', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
static void c3(struct params *q) { char buf[8] = "abc"; struct str s = {.p = buf, .len = 3}; m7(s, q); }
// expected-error@+1 {{'s' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be passed to 'm9', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
static void c4(struct params *q) { char buf[8] = "abc"; struct str s = {.p = buf, .len = 3}; m9(global, s, q); }
struct own { char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED text; };
static void n6(struct own *o, struct params *p) { struct str b = {.p = o->text, .len = strlen(o->text)}; p->at[0].name = (struct str){.p = b.p + 1, .len = b.len - 1}; }
void own_drop(struct own *WEAVEC_DROPS o);
// expected-error@+1 {{'p.at[...].name.p' was taken from 'o' before the call to 'own_drop', which may release or replace what 'o' owns [weavec-safe:stale-borrow]}}
static int c5(struct own *o) { struct params p = {0}; n6(o, &p); own_drop(o); return p.at[0].name.p[0]; }
