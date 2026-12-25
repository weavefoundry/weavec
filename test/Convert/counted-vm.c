// A bytecode machine whose strings are counted (RFC 0064).
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum {
  OP_CONST,
  OP_ADD,
  OP_CAT,
  OP_PRINT,
  OP_DUP,
  OP_POP,
  OP_JZ,
  OP_JMP,
  OP_DEC,
  OP_HALT
};
typedef enum { V_NUM, V_STR } vtype;
typedef struct obj {
  int refs;
  size_t len;
  char *chars;
} obj;
typedef struct {
  vtype type;
  union {
    double num;
    obj *str;
  } as;
} value;
typedef struct {
  unsigned char *code;
  int count, cap;
  value *consts;
  int nconsts, cconsts;
} chunk;
typedef struct {
  value stack[64];
  int top;
  chunk *chunk;
} vm;
static obj *str_new(const char *s, size_t n) {
  obj *o = malloc(sizeof *o);
  if (!o)
    exit(1);
  o->refs = 1;
  o->len = n;
  o->chars = malloc(n + 1);
  if (!o->chars)
    exit(1);
  memcpy(o->chars, s, n);
  o->chars[n] = 0;
  return o;
}
static value retain(value v) {
  if (v.type == V_STR)
    v.as.str->refs++;
  return v;
}
static void release(value v) {
  if (v.type == V_STR && --v.as.str->refs == 0) {
    free(v.as.str->chars);
    free(v.as.str);
  }
}
static void emit(chunk *c, int byte) {
  if (c->count + 1 > c->cap) {
    c->cap = c->cap < 8 ? 8 : c->cap * 2;
    c->code = realloc(c->code, c->cap);
    if (!c->code)
      exit(1);
  }
  c->code[c->count++] = (unsigned char)byte;
}
static int constant(chunk *c, value v) {
  if (c->nconsts + 1 > c->cconsts) {
    c->cconsts = c->cconsts < 8 ? 8 : c->cconsts * 2;
    c->consts = realloc(c->consts, sizeof(value) * c->cconsts);
    if (!c->consts)
      exit(1);
  }
  c->consts[c->nconsts] = v;
  return c->nconsts++;
}
static void push(vm *m, value v) {
  if (m->top == 64) {
    fprintf(stderr, "overflow\n");
    exit(1);
  }
  m->stack[m->top++] = v;
}
static value pop(vm *m) {
  return m->stack[--m->top];
}
static value num(double d) {
  value v;
  v.type = V_NUM;
  v.as.num = d;
  return v;
}
static value str(const char *s) {
  value v;
  v.type = V_STR;
  v.as.str = str_new(s, strlen(s));
  return v;
}
static void show(value v) {
  if (v.type == V_NUM)
    printf("%g\n", v.as.num);
  else
    printf("%s\n", v.as.str->chars);
}
static void run(vm *m) {
  for (int ip = 0;;) {
    switch (m->chunk->code[ip++]) {
    case OP_CONST:
      push(m, retain(m->chunk->consts[m->chunk->code[ip++]]));
      break;
    case OP_ADD: {
      value b = pop(m), a = pop(m);
      push(m, num(a.as.num + b.as.num));
      break;
    }
    case OP_CAT: {
      value b = pop(m), a = pop(m);
      size_t n = a.as.str->len + b.as.str->len;
      char *joined = malloc(n + 1);
      memcpy(joined, a.as.str->chars, a.as.str->len);
      memcpy(joined + a.as.str->len, b.as.str->chars, b.as.str->len + 1);
      value r;
      r.type = V_STR;
      r.as.str = str_new(joined, n);
      free(joined);
      release(a);
      release(b);
      push(m, r);
      break;
    }
    case OP_PRINT: {
      value v = pop(m);
      show(v);
      release(v);
      break;
    }
    case OP_DUP:
      push(m, retain(m->stack[m->top - 1]));
      break;
    case OP_POP:
      release(pop(m));
      break;
    case OP_DEC:
      m->stack[m->top - 1].as.num--;
      break;
    case OP_JZ: {
      int to = m->chunk->code[ip++];
      if (m->stack[m->top - 1].as.num == 0)
        ip = to;
      break;
    }
    case OP_JMP:
      ip = m->chunk->code[ip];
      break;
    case OP_HALT:
      return;
    }
  }
}
static void chunk_free(chunk *c) {
  for (int i = 0; i < c->nconsts; i++)
    release(c->consts[i]);
  free(c->consts);
  free(c->code);
  memset(c, 0, sizeof *c);
}
int main(void) {
  chunk c = {0};
  vm m;
  m.top = 0;
  m.chunk = &c;
  int hello = constant(&c, str("hello, ")), world = constant(&c, str("world")),
      three = constant(&c, num(3)), half = constant(&c, num(0.5));
  emit(&c, OP_CONST);
  emit(&c, hello);
  emit(&c, OP_CONST);
  emit(&c, world);
  emit(&c, OP_CAT);
  emit(&c, OP_DUP);
  emit(&c, OP_PRINT);
  emit(&c, OP_PRINT);
  emit(&c, OP_CONST);
  emit(&c, three);
  emit(&c, OP_CONST);
  emit(&c, half);
  emit(&c, OP_ADD);
  emit(&c, OP_PRINT);
  emit(&c, OP_CONST);
  emit(&c, three);
  int loop = c.count;
  emit(&c, OP_JZ);
  int patch = c.count;
  emit(&c, 0);
  emit(&c, OP_DUP);
  emit(&c, OP_PRINT);
  emit(&c, OP_DEC);
  emit(&c, OP_JMP);
  emit(&c, loop);
  c.code[patch] = (unsigned char)c.count;
  emit(&c, OP_POP);
  emit(&c, OP_HALT);
  run(&m);
  chunk_free(&c);
  return 0;
}
