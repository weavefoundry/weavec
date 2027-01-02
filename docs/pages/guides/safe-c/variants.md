---
title: Values of several types
description: Use tagged unions, structs that begin with another struct, void pointers and container_of in Safe C, with a check that the type is the right one.
lead: C often keeps one of several types in one place. Safe C lets you, and checks that you use the one that is there.
keywords: [WEAVEC_TAGGED_BY, WEAVEC_WHEN, union, void pointer, container_of, cast]
---

## Tagged unions

Say which field is the tag, and which values of it each member is for:

```c title="value.c"
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

enum kind { NUMBER, TEXT };

struct value {
  enum kind kind;
  union {
    double number WEAVEC_WHEN(NUMBER);
    char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED text WEAVEC_WHEN(TEXT);
  } as WEAVEC_TAGGED_BY(kind);
};

WEAVEC_SAFE double as_number(const struct value *v) {
  switch (v->kind) {
  case NUMBER:
    return v->as.number;
  case TEXT:
    return strtod(v->as.text, NULL);
  }
  return 0;
}

WEAVEC_SAFE double careless(const struct value *v) { return v->as.number; }

int main(int argc, char **argv) {
  struct value v = {.kind = argc > 1 ? TEXT : NUMBER};
  printf("%g\n", careless(&v));
  return 0;
}
```

The compiler adds a comparison of the tag where you use a member. Inside the right `case` it is redundant, and the optimizer removes it. Where you did not test the tag, it is what stops the program:

```console run
$ weavec-cc -O2 value.c -o value
$ ./value
0
$ ./value text
weavec: union-member at value.c:25:61: 'number' read while 'kind' is 1
...
```

When you change what is stored:

1. Free what the old member owns.
2. Set the tag. This clears the union.
3. Set the new member.

```c accepted
enum kind { NUMBER, TEXT };
struct value {
  enum kind kind;
  union {
    double number WEAVEC_WHEN(NUMBER);
    char *WEAVEC_OWNED text WEAVEC_WHEN(TEXT);
  } as WEAVEC_TAGGED_BY(kind);
};

void set_number(struct value *v, double number) {
  if (v->kind == TEXT) {
    free(v->as.text);
    v->as.text = NULL;
  }
  v->kind = NUMBER;
  v->as.number = number;
}
```

Steps 2 and 3 belong in one function. The compiler looks at one function at a time, so it does not know that a `value_new(TEXT)` you called has already set the tag. Set it again before the member: that is an assignment, and no more.

Copying a struct whose union owns something moves the owner, so a `const` struct cannot be copied that way. Test the tag right before the copy, and make a new block for the kinds that own one:

```c accepted
enum kind { NUMBER, TEXT };
struct value {
  enum kind kind;
  union {
    double number WEAVEC_WHEN(NUMBER);
    char *WEAVEC_OWNED text WEAVEC_WHEN(TEXT);
  } as WEAVEC_TAGGED_BY(kind);
};

struct value value_copy(const struct value *v) {
  if (v->kind == TEXT) {
    struct value copy = {.kind = TEXT};
    copy.as.text = strdup(v->as.text);
    return copy;
  }
  return *v;  // a number: it owns nothing
}
```

A local whose union may own something must be released before the function returns, unless a test of the tag says that nothing is there. A function that releases the struct is the simplest way:

```c rejected owner-leak
enum kind { NUMBER, TEXT };
struct value {
  enum kind kind;
  union {
    double number WEAVEC_WHEN(NUMBER);
    char *WEAVEC_OWNED text WEAVEC_WHEN(TEXT);
  } as WEAVEC_TAGGED_BY(kind);
};
struct value parse(const char *s);

double number_in(const char *s) {
  struct value v = parse(s);
  if (v.kind == NUMBER)
    return v.as.number;
  return 0;  // the text is lost
}
```

```c accepted
enum kind { NUMBER, TEXT };
struct value {
  enum kind kind;
  union {
    double number WEAVEC_WHEN(NUMBER);
    char *WEAVEC_OWNED text WEAVEC_WHEN(TEXT);
  } as WEAVEC_TAGGED_BY(kind);
};
struct value parse(const char *s);
void value_free(struct value *WEAVEC_DROPS v);

double number_in(const char *s) {
  struct value v = parse(s);
  double n = v.kind == NUMBER ? v.as.number : 0;
  value_free(&v);
  return n;
}
```

A function that takes such a struct by value and only reads it declares the parameter `struct value WEAVEC_BORROWED v`.

Copy the whole struct and not the union alone. If the tag shares its field with other bits, give a mask: `WEAVEC_TAGGED_BY(flags, 0x3f)`. The mask may be a macro of your program. One field may be the tag of several unions of the struct, each with its own mask.

A function may work on one member. Give it the address in the call, and not through a variable:

```c accepted
enum kind { NUMBER, POINT };
struct point { int x, y; const char *WEAVEC_NULL_TERMINATED name; };
struct value {
  enum kind kind;
  union {
    double number WEAVEC_WHEN(NUMBER);
    struct point point WEAVEC_WHEN(POINT);
  } as WEAVEC_TAGGED_BY(kind);
};
void point_move(struct point *p, int dx, int dy);

void value_move(struct value *v, int dx, int dy) {
  if (v->kind == POINT)
    point_move(&v->as.point, dx, dy);
}
```

The function must not keep the pointer. If something changes `v->kind` before the call returns, the program stops with `union-member`.

<!-- since 0.26.0 -->

Version %VERSION% rejects the address of a member in a call.

<!-- /since -->

A union with no tag can still be read as any member that holds no pointer, as you would to see the bits of a `float`.

## A struct that begins with another

A common header, with a type in it, followed by the rest:

```c accepted
enum { TYPE_STRING = 1 };
struct object { int type; };
struct string {
  struct object header;
  size_t length;
};

size_t length_of(struct object *o) {
  return o->type == TYPE_STRING ? ((struct string *)o)->length : 0;
}
```

Going from `struct string` to its header needs no check. Going back asks the runtime whether a `struct string` is really there. If not, the program stops with `bad-cast`.

A function that releases one kind of object converts first, and frees what that kind owns:

```c accepted
struct shape { struct shape *WEAVEC_OWNED next; };
struct label { struct shape base; char *WEAVEC_OWNED text; };

void label_free(struct shape *WEAVEC_OWNED s) {
  struct label *l = (struct label *)s;
  free(l->text);
  free(l);
}
```

The program checks at `free(l)` that `l->base.next` owns nothing, so take an object out of its list before you release it.

## void pointers

A callback often receives its context as `void *`. Convert it as you always have:

```c accepted
struct server { int port; };

int on_request(void *context) {
  struct server *server = context;
  return server->port;
}
```

The conversion is checked the same way, and so is `container_of`, which goes from a member to the struct around it.

The runtime knows the type of every heap block whose allocation says so, such as `malloc(sizeof *p)`. It also knows the type of each global, and of each local of a safe function that becomes a `void *`. Memory it knows nothing about, such as a mapping, is believed. `WEAVEC_RT_STATS=1` counts those conversions.

## Lists of links inside the objects

A list of `struct link` members finds objects of any type, and owns none of them: each link points into the middle of a block. What `container_of` gives is a reference. So let something else own the objects, such as a member of their own type or an array, and keep the links to find them by:

```c accepted
struct link { struct link *prev, *next; };
struct task {
  struct link ready;                // refers to its neighbors
  struct task *WEAVEC_OWNED next;   // owns the next task
};
struct tasks { struct task *WEAVEC_OWNED all; struct link ready; };

struct task *first_ready(struct tasks *t) {
  struct link *l = t->ready.next;
  if (l == &t->ready)
    return NULL;
  return (struct task *)((char *)l - offsetof(struct task, ready));
}

void task_finish(struct tasks *t, struct task *done) {
  done->ready.prev->next = done->ready.next;
  done->ready.next->prev = done->ready.prev;
  struct task *WEAVEC_OWNED *at = &t->all;
  while (*at && *at != done)
    at = &(*at)->next;
  if (!*at)
    return;
  *at = done->next;
  free(done);
}
```

If the objects are in one such list only, one list of typed members (`struct task *WEAVEC_OWNED next, *prev;`) does both.

## The rules behind this

[pointer-cast](/reference/rules/pointer-cast/), [union-pointer](/reference/rules/union-pointer/) and [pointer-bytes](/reference/rules/pointer-bytes/).
