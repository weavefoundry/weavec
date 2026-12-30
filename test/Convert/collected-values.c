// Values of a virtual machine that refer to objects of a heap that a function
// marks and another sweeps: the struct that the objects begin with is
// WEAVEC_ALIASED (RFC 0068, amendment 10).
// RUN: %convert %s
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef enum { V_NIL, V_BOOL, V_NUM, V_OBJ } vtag;
typedef enum { O_STR, O_TABLE, O_CLOSURE } otag;
typedef struct obj {
  otag tag;
  bool marked;
  struct obj *next;
} obj;
typedef struct value {
  vtag tag;
  union {
    bool b;
    double n;
    obj *o;
  } as;
} value;
typedef struct str {
  obj head;
  uint32_t hash;
  size_t len;
  char chars[];
} str;
typedef struct entry {
  str *key;
  value val;
} entry;
typedef struct table {
  obj head;
  entry *at;
  size_t count, cap;
} table;
typedef struct code {
  uint8_t *ops;
  size_t nops, cops;
  value *consts;
  size_t nconsts, cconsts;
  int arity;
  char *name;
} code;
typedef struct closure {
  obj head;
  const code *fn;
  value *up;
  size_t nup;
} closure;
typedef struct frame {
  closure *cl;
  size_t ip, base;
} frame;
typedef struct vm {
  value stack[256];
  size_t top;
  frame frames[32];
  size_t nframes;
  obj *objects;
  size_t bytes, limit;
  size_t collections;
  table *globals;
} vm;
enum {
  OP_CONST,
  OP_ADD,
  OP_SUB,
  OP_LT,
  OP_CAT,
  OP_GETL,
  OP_SETL,
  OP_GETG,
  OP_SETG,
  OP_JMPF,
  OP_JMP,
  OP_CALL,
  OP_RET,
  OP_PRINT,
  OP_POP,
  OP_NEWT,
  OP_SETT,
  OP_GETT,
  OP_CLOSE,
  OP_GETU,
  OP_SETU
};
static void die(const char *m) {
  fprintf(stderr, "%s\n", m);
  exit(1);
}
static value num(double n) {
  value v = {V_NUM, {0}};
  v.as.n = n;
  return v;
}
static value nil(void) {
  value v = {V_NIL, {0}};
  return v;
}
static value from(obj *o) {
  value v = {V_OBJ, {0}};
  v.as.o = o;
  return v;
}
static void mark(obj *o);
static void mark_value(value v) {
  if (v.tag == V_OBJ)
    mark(v.as.o);
}
static void mark(obj *o) {
  if (!o || o->marked)
    return;
  o->marked = true;
  if (o->tag == O_TABLE) {
    table *t = (table *)o;
    for (size_t i = 0; i < t->cap; i++)
      if (t->at[i].key) {
        mark(&t->at[i].key->head);
        mark_value(t->at[i].val);
      }
  } else if (o->tag == O_CLOSURE) {
    closure *c = (closure *)o;
    for (size_t i = 0; i < c->nup; i++)
      mark_value(c->up[i]);
  }
}
static void obj_free(vm *m, obj *o) {
  switch (o->tag) {
  case O_STR:
    m->bytes -= sizeof(str) + ((str *)o)->len + 1;
    break;
  case O_TABLE: {
    table *t = (table *)o;
    m->bytes -= sizeof *t + t->cap * sizeof *t->at;
    free(t->at);
    break;
  }
  case O_CLOSURE: {
    closure *c = (closure *)o;
    m->bytes -= sizeof *c + c->nup * sizeof *c->up;
    free(c->up);
    break;
  }
  }
  free(o);
}
static void collect(vm *m) {
  for (size_t i = 0; i < m->top; i++)
    mark_value(m->stack[i]);
  for (size_t i = 0; i < m->nframes; i++)
    mark(&m->frames[i].cl->head);
  if (m->globals)
    mark(&m->globals->head);
  obj **p = &m->objects;
  while (*p) {
    obj *o = *p;
    if (o->marked) {
      o->marked = false;
      p = &o->next;
    } else {
      *p = o->next;
      obj_free(m, o);
    }
  }
  m->limit = m->bytes * 2 + 1024;
  m->collections++;
}
static void *obj_new(vm *m, otag tag, size_t size) {
  if (m->bytes + size > m->limit)
    collect(m);
  obj *o = calloc(1, size);
  if (!o)
    die("memory");
  o->tag = tag;
  o->next = m->objects;
  m->objects = o;
  m->bytes += size;
  return o;
}
static uint32_t hash(const char *s, size_t n) {
  uint32_t h = 2166136261u;
  while (n--)
    h = (h ^ (uint8_t)*s++) * 16777619u;
  return h;
}
static str *str_new(vm *m, const char *s, size_t n) {
  str *o = obj_new(m, O_STR, sizeof *o + n + 1);
  memcpy(o->chars, s, n);
  o->chars[n] = '\0';
  o->len = n;
  o->hash = hash(s, n);
  return o;
}
static entry *find(entry *at, size_t cap, const str *k) {
  for (size_t i = k->hash & (cap - 1);; i = (i + 1) & (cap - 1))
    if (!at[i].key || (at[i].key->hash == k->hash && at[i].key->len == k->len &&
                       !memcmp(at[i].key->chars, k->chars, k->len)))
      return &at[i];
}
static void table_set(vm *m, table *t, str *k, value v) {
  if ((t->count + 1) * 4 > t->cap * 3) {
    size_t cap = t->cap ? t->cap * 2 : 8;
    entry *at = calloc(cap, sizeof *at);
    if (!at)
      die("memory");
    for (size_t i = 0; i < t->cap; i++)
      if (t->at[i].key)
        *find(at, cap, t->at[i].key) = t->at[i];
    m->bytes += (cap - t->cap) * sizeof *at;
    free(t->at);
    t->at = at;
    t->cap = cap;
  }
  entry *e = find(t->at, t->cap, k);
  if (!e->key) {
    e->key = k;
    t->count++;
  }
  e->val = v;
}
static value table_get(const table *t, const str *k) {
  if (!t->cap)
    return nil();
  const entry *e = find(t->at, t->cap, k);
  return e->key ? e->val : nil();
}
static void emit(code *c, int op) {
  if (c->nops == c->cops) {
    c->cops = c->cops ? c->cops * 2 : 16;
    c->ops = realloc(c->ops, c->cops);
    if (!c->ops)
      die("memory");
  }
  c->ops[c->nops++] = (uint8_t)op;
}
static void emit2(code *c, int op, int arg) {
  emit(c, op);
  emit(c, arg);
}
static int constant(code *c, value v) {
  if (c->nconsts == c->cconsts) {
    c->cconsts = c->cconsts ? c->cconsts * 2 : 8;
    c->consts = realloc(c->consts, c->cconsts * sizeof *c->consts);
    if (!c->consts)
      die("memory");
  }
  c->consts[c->nconsts] = v;
  return (int)c->nconsts++;
}
static void code_free(code *c) {
  free(c->ops);
  free(c->consts);
  free(c->name);
}
static void push(vm *m, value v) {
  if (m->top == 256)
    die("stack overflow");
  m->stack[m->top++] = v;
}
static value pop(vm *m) { return m->stack[--m->top]; }
static str *as_str(value v) {
  if (v.tag != V_OBJ || v.as.o->tag != O_STR)
    die("not a string");
  return (str *)v.as.o;
}
static table *as_table(value v) {
  if (v.tag != V_OBJ || v.as.o->tag != O_TABLE)
    die("not a table");
  return (table *)v.as.o;
}
static double as_num(value v) {
  if (v.tag != V_NUM)
    die("not a number");
  return v.as.n;
}
static void print_value(value v) {
  switch (v.tag) {
  case V_NIL:
    printf("nil");
    break;
  case V_BOOL:
    printf(v.as.b ? "true" : "false");
    break;
  case V_NUM:
    printf("%g", v.as.n);
    break;
  case V_OBJ:
    switch (v.as.o->tag) {
    case O_STR:
      printf("%s", ((str *)v.as.o)->chars);
      break;
    case O_TABLE:
      printf("table[%zu]", ((table *)v.as.o)->count);
      break;
    case O_CLOSURE:
      printf("<%s>", ((closure *)v.as.o)->fn->name);
      break;
    }
  }
}
static closure *closure_new(vm *m, const code *fn, size_t nup) {
  closure *c = obj_new(m, O_CLOSURE, sizeof *c);
  c->fn = fn;
  if (nup) {
    c->up = calloc(nup, sizeof *c->up);
    if (!c->up)
      die("memory");
    m->bytes += nup * sizeof *c->up;
  }
  c->nup = nup;
  return c;
}
static void run(vm *m, const code *main_code, const code *const *fns) {
  closure *top = closure_new(m, main_code, 0);
  m->frames[m->nframes++] = (frame){top, 0, 0};
  while (m->nframes) {
    frame *f = &m->frames[m->nframes - 1];
    const code *c = f->cl->fn;
    uint8_t op = c->ops[f->ip++];
    switch (op) {
    case OP_CONST:
      push(m, c->consts[c->ops[f->ip++]]);
      break;
    case OP_ADD: {
      double b = as_num(pop(m)), a = as_num(pop(m));
      push(m, num(a + b));
      break;
    }
    case OP_SUB: {
      double b = as_num(pop(m)), a = as_num(pop(m));
      push(m, num(a - b));
      break;
    }
    case OP_LT: {
      double b = as_num(pop(m)), a = as_num(pop(m));
      value v = {V_BOOL, {0}};
      v.as.b = a < b;
      push(m, v);
      break;
    }
    case OP_CAT: {
      str *b = as_str(m->stack[m->top - 1]);
      str *a = as_str(m->stack[m->top - 2]);
      size_t n = a->len + b->len;
      str *s = obj_new(m, O_STR, sizeof *s + n + 1);
      memcpy(s->chars, a->chars, a->len);
      memcpy(s->chars + a->len, b->chars, b->len + 1);
      s->len = n;
      s->hash = hash(s->chars, n);
      m->top -= 2;
      push(m, from(&s->head));
      break;
    }
    case OP_GETL:
      push(m, m->stack[f->base + c->ops[f->ip++]]);
      break;
    case OP_SETL:
      m->stack[f->base + c->ops[f->ip++]] = pop(m);
      break;
    case OP_GETG:
      push(m, table_get(m->globals, as_str(c->consts[c->ops[f->ip++]])));
      break;
    case OP_SETG: {
      str *k = as_str(c->consts[c->ops[f->ip++]]);
      table_set(m, m->globals, k, m->stack[m->top - 1]);
      m->top--;
      break;
    }
    case OP_JMPF: {
      uint8_t to = c->ops[f->ip++];
      value v = pop(m);
      if (v.tag == V_NIL || (v.tag == V_BOOL && !v.as.b))
        f->ip = to;
      break;
    }
    case OP_JMP:
      f->ip = c->ops[f->ip];
      break;
    case OP_CALL: {
      uint8_t n = c->ops[f->ip++];
      value callee = m->stack[m->top - n - 1];
      if (callee.tag != V_OBJ || callee.as.o->tag != O_CLOSURE)
        die("not callable");
      closure *k = (closure *)callee.as.o;
      if (k->fn->arity != n)
        die("arity");
      if (m->nframes == 32)
        die("too deep");
      m->frames[m->nframes++] = (frame){k, 0, m->top - n};
      break;
    }
    case OP_RET: {
      value v = pop(m);
      size_t base = f->base;
      m->nframes--;
      if (m->nframes) {
        m->top = base - 1;
        push(m, v);
      } else
        m->top = 0;
      break;
    }
    case OP_PRINT:
      print_value(pop(m));
      printf("\n");
      break;
    case OP_POP:
      m->top--;
      break;
    case OP_NEWT: {
      table *t = obj_new(m, O_TABLE, sizeof *t);
      push(m, from(&t->head));
      break;
    }
    case OP_SETT: {
      table *t = as_table(m->stack[m->top - 3]);
      table_set(m, t, as_str(m->stack[m->top - 2]), m->stack[m->top - 1]);
      m->top -= 2;
      break;
    }
    case OP_GETT: {
      value v = table_get(as_table(m->stack[m->top - 2]),
                          as_str(m->stack[m->top - 1]));
      m->top -= 2;
      push(m, v);
      break;
    }
    case OP_CLOSE: {
      const code *fn = fns[c->ops[f->ip++]];
      uint8_t n = c->ops[f->ip++];
      closure *k = closure_new(m, fn, n);
      for (size_t i = 0; i < n; i++)
        k->up[i] = m->stack[m->top - n + i];
      m->top -= n;
      push(m, from(&k->head));
      break;
    }
    case OP_GETU:
      push(m, f->cl->up[c->ops[f->ip++]]);
      break;
    case OP_SETU:
      f->cl->up[c->ops[f->ip++]] = pop(m);
      break;
    }
  }
}
int main(void) {
  static vm m;
  m.limit = 512;
  m.globals = obj_new(&m, O_TABLE, sizeof(table));
  code fib = {0}, counter = {0}, mainc = {0};
  char nm[8];
  strcpy(nm, "fib");
  fib.name = strdup(nm);
  counter.name = strdup("counter");
  mainc.name = strdup("main");
  fib.arity = 1;
  /* names live as globals so that the collector keeps them */
  value sfib = from(&str_new(&m, "fib", 3)->head);
  push(&m, sfib);
  table_set(&m, m.globals, as_str(sfib), sfib);
  value kx = from(&str_new(&m, "x", 1)->head);
  push(&m, kx);
  table_set(&m, m.globals, as_str(kx), kx);
  value ks = from(&str_new(&m, "ab", 2)->head);
  push(&m, ks);
  table_set(&m, m.globals, as_str(ks), ks);
  {
    int g = constant(&fib, sfib), two = constant(&fib, num(2)),
        one = constant(&fib, num(1));
    emit2(&fib, OP_GETL, 0);
    emit2(&fib, OP_CONST, two);
    emit(&fib, OP_LT);
    emit2(&fib, OP_JMPF, 10);
    emit2(&fib, OP_GETL, 0);
    emit(&fib, OP_RET);
    emit2(&fib, OP_GETG, g);
    emit2(&fib, OP_GETL, 0);
    emit2(&fib, OP_CONST, one);
    emit(&fib, OP_SUB);
    emit2(&fib, OP_CALL, 1);
    emit2(&fib, OP_GETG, g);
    emit2(&fib, OP_GETL, 0);
    emit2(&fib, OP_CONST, two);
    emit(&fib, OP_SUB);
    emit2(&fib, OP_CALL, 1);
    emit(&fib, OP_ADD);
    emit(&fib, OP_RET);
  }
  {
    int one = constant(&counter, num(1));
    emit2(&counter, OP_GETU, 0);
    emit2(&counter, OP_CONST, one);
    emit(&counter, OP_ADD);
    emit2(&counter, OP_SETU, 0);
    emit2(&counter, OP_GETU, 0);
    emit(&counter, OP_RET);
  }
  {
    int g = constant(&mainc, sfib), x = constant(&mainc, kx),
        s = constant(&mainc, ks), n12 = constant(&mainc, num(12)),
        n40 = constant(&mainc, num(40)), n0 = constant(&mainc, num(0)),
        n1 = constant(&mainc, num(1));
    emit(&mainc, OP_CLOSE);
    emit(&mainc, 0);
    emit(&mainc, 0);
    emit2(&mainc, OP_SETG, g);
    emit2(&mainc, OP_GETG, g);
    emit2(&mainc, OP_CONST, n12);
    emit2(&mainc, OP_CALL, 1);
    emit(&mainc, OP_PRINT);
    emit2(&mainc, OP_CONST, n40);
    emit(&mainc, OP_CLOSE);
    emit(&mainc, 1);
    emit(&mainc, 1);
    emit2(&mainc, OP_SETL, 0);
    emit2(&mainc, OP_GETL, 0);
    emit2(&mainc, OP_CALL, 0);
    emit(&mainc, OP_PRINT);
    emit2(&mainc, OP_GETL, 0);
    emit2(&mainc, OP_CALL, 0);
    emit(&mainc, OP_PRINT);
    emit(&mainc, OP_NEWT);
    emit2(&mainc, OP_SETL, 1);
    emit2(&mainc, OP_CONST, s);
    emit2(&mainc, OP_SETL, 2);
    emit2(&mainc, OP_CONST, n0);
    size_t loop = mainc.nops;
    emit2(&mainc, OP_CONST, n1);
    emit(&mainc, OP_ADD);
    emit2(&mainc, OP_SETL, 0);
    emit2(&mainc, OP_GETL, 2);
    emit2(&mainc, OP_CONST, s);
    emit(&mainc, OP_CAT);
    emit2(&mainc, OP_SETL, 2);
    emit2(&mainc, OP_GETL, 1);
    emit2(&mainc, OP_GETL, 2);
    emit2(&mainc, OP_GETL, 0);
    emit(&mainc, OP_SETT);
    emit(&mainc, OP_POP);
    emit2(&mainc, OP_GETL, 0);
    emit2(&mainc, OP_GETL, 0);
    emit2(&mainc, OP_CONST, n40);
    emit(&mainc, OP_LT);
    emit2(&mainc, OP_JMPF, (int)mainc.nops + 4);
    emit2(&mainc, OP_JMP, (int)loop);
    emit(&mainc, OP_POP);
    emit2(&mainc, OP_GETL, 1);
    emit(&mainc, OP_PRINT);
    emit2(&mainc, OP_GETL, 1);
    emit2(&mainc, OP_GETL, 2);
    emit(&mainc, OP_GETT);
    emit(&mainc, OP_PRINT);
    emit2(&mainc, OP_GETL, 1);
    emit2(&mainc, OP_CONST, x);
    emit(&mainc, OP_GETT);
    emit(&mainc, OP_PRINT);
    emit2(&mainc, OP_CONST, n0);
    emit(&mainc, OP_RET);
  }
  const code *fns[] = {&fib, &counter};
  run(&m, &mainc, fns);
  printf("collected: %s\n", m.collections ? "yes" : "no");
  m.globals = NULL;
  m.top = 0;
  m.nframes = 0;
  collect(&m);
  printf("left %zu\n", m.bytes);
  code_free(&fib);
  code_free(&counter);
  code_free(&mainc);
  return 0;
}
