// RFC 0061 amendment 60: a union's tag is read from an `else`, from a test that
// leaves the function, from `!=` and from two tests joined by `||`.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/value.c
// RUN: %weavec fix %t/value.c -- -std=gnu17 -w 2>&1 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s < %t/value.c
// FIX: 2 after
#include <stdlib.h>
#include <string.h>
enum kind { STR, LIST };
struct item {
  char *text;
};
// 1: `else` with two kinds
// CHECK-LABEL: struct a {
// CHECK: str WEAVEC_WHEN(STR);
// CHECK: WEAVEC_WHEN(LIST);
// CHECK: } u WEAVEC_TAGGED_BY(kind);
struct a {
  enum kind kind;
  union {
    const char *str;
    struct {
      struct item *head;
    } list;
  } u;
};
int fa(const struct a *e) {
  if (e->kind == STR)
    return e->u.str[0];
  else
    return e->u.list.head != NULL;
}
// 2: leaves early
// CHECK-LABEL: struct b {
// CHECK: str WEAVEC_WHEN(STR);
// CHECK: WEAVEC_WHEN(LIST);
// CHECK: } u WEAVEC_TAGGED_BY(kind);
struct b {
  enum kind kind;
  union {
    const char *str;
    struct {
      struct item *head;
    } list;
  } u;
};
size_t fb(const struct b *e) {
  if (!e || e->kind != STR)
    return 0;
  return strlen(e->u.str);
}
size_t gb(const struct b *e) {
  if (e->kind != LIST) {
    return 0;
  }
  return e->u.list.head != NULL;
}
// 3: || on the right
// CHECK-LABEL: struct c {
// CHECK: str WEAVEC_WHEN(3);
// CHECK: WEAVEC_WHEN(4);
// CHECK: } u WEAVEC_TAGGED_BY(kind);
struct c {
  int kind;
  union {
    const char *str;
    struct item *head;
  } u;
};
int fc(const struct c *e) { return e->kind != 3 || e->u.str[0] == 'x'; }
int gc(const struct c *e) { return e->kind == 4 ? e->u.head->text[0] : 0; }
// 4: three kinds: an else after two tests
enum three { NONE, NAME, NEXT };
// CHECK-LABEL: struct d {
// CHECK: str WEAVEC_WHEN(NAME);
// CHECK: WEAVEC_WHEN(NEXT);
// CHECK: } u WEAVEC_TAGGED_BY(kind);
struct d {
  enum three kind;
  union {
    const char *str;
    struct item *head;
  } u;
};
int fd(const struct d *e) {
  if (e->kind == NONE)
    return 0;
  else if (e->kind == NAME)
    return e->u.str[0];
  else
    return e->u.head->text[0];
}
// 5: an else of three: not known
// CHECK-LABEL: struct e {
// CHECK: {{^}}  } u;
struct e {
  enum three kind;
  union {
    const char *str;
    struct item *head;
  } u;
};
int fe(const struct e *e) {
  if (e->kind == NAME)
    return e->u.str[0];
  else
    return e->u.head->text[0];
}
// 6: another field is tested on the way: says nothing
// CHECK-LABEL: struct f {
// CHECK: str WEAVEC_WHEN(STR);
// CHECK: WEAVEC_WHEN(LIST);
// CHECK: } u WEAVEC_TAGGED_BY(kind);
struct f {
  enum kind kind;
  int state;
  union {
    const char *str;
    struct item *head;
  } u;
};
int ff(const struct f *e) {
  if (e->state != 1)
    return 0;
  return e->u.str[0];
}
int gf(const struct f *e) {
  if (e->kind == STR)
    return e->u.str[0];
  return e->u.head->text[0];
}
// 7: the tag is assigned after the test
// CHECK-LABEL: struct g {
// CHECK: str WEAVEC_WHEN(STR);
// CHECK: WEAVEC_WHEN(LIST);
// CHECK: } u WEAVEC_TAGGED_BY(kind);
struct g {
  enum kind kind;
  union {
    const char *str;
    struct item *head;
  } u;
};
int fg(struct g *e, struct item *i) {
  if (e->kind != STR)
    return 0;
  e->kind = LIST;
  e->u.head = i;
  return e->u.head->text[0];
}
int gg(const struct g *e) { return e->kind == STR ? e->u.str[0] : 0; }
// 8: one of two
// CHECK-LABEL: struct h {
// CHECK: str WEAVEC_WHEN(1, 2);
// CHECK: WEAVEC_WHEN(3);
// CHECK: } u WEAVEC_TAGGED_BY(kind);
struct h {
  int kind;
  union {
    const char *str;
    struct item *head;
  } u;
};
int fh(const struct h *e) {
  if (e->kind == 1 || e->kind == 2)
    return e->u.str[0];
  return !(e->kind == 3) ? 0 : e->u.head->text[0];
}
