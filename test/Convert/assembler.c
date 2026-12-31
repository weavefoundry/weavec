// An assembler and a linker: macros, symbols and relocations of objects that a
// struct owns while they are made.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
  OP_HALT,
  OP_PUSH,
  OP_ADD,
  OP_SUB,
  OP_JNZ,
  OP_DUP,
  OP_OUT,
  OP_CALL,
  OP_RET,
  OP_LOAD,
  OP_STORE,
  OP_POP
};
static const struct {
  const char *name;
  uint8_t op;
  bool arg;
} ops[] = {{"halt", OP_HALT, false},  {"push", OP_PUSH, true},
           {"add", OP_ADD, false},    {"sub", OP_SUB, false},
           {"jnz", OP_JNZ, true},     {"dup", OP_DUP, false},
           {"out", OP_OUT, false},    {"call", OP_CALL, true},
           {"ret", OP_RET, false},    {"load", OP_LOAD, true},
           {"store", OP_STORE, true}, {"pop", OP_POP, false}};

typedef struct {
  uint8_t *data;
  size_t len, cap;
} Buf;
typedef struct Symbol {
  char *name;
  int section;
  size_t offset;
  bool defined, global;
  struct Symbol *next;
} Symbol;
typedef struct {
  int section;
  size_t offset;
  Symbol *symbol;
} Reloc;
typedef struct Object {
  char *name;
  Buf sections[2];
  Symbol *symbols;
  Reloc *relocs;
  size_t n_relocs, cap_relocs;
  struct Object *next;
} Object;
typedef struct Macro {
  char *name;
  char **params;
  int n_params;
  char **lines;
  int n_lines, cap_lines;
  struct Macro *next;
} Macro;
typedef struct {
  Object *obj;
  Macro *macros;
  Macro *open;
  int section, line, errors, depth;
} Asm;

static void *need(void *p) {
  if (!p) {
    fputs("memory\n", stderr);
    exit(1);
  }
  return p;
}
static void put(Buf *b, uint8_t v) {
  if (b->len == b->cap) {
    b->cap = b->cap ? b->cap * 2 : 16;
    b->data = need(realloc(b->data, b->cap));
  }
  b->data[b->len++] = v;
}
static void put32(Buf *b, uint32_t v) {
  for (int i = 0; i < 4; i++)
    put(b, (uint8_t)(v >> (8 * i)));
}
static Symbol *symbol(Object *o, const char *name) {
  Symbol **at = &o->symbols;
  for (; *at; at = &(*at)->next)
    if (strcmp((*at)->name, name) == 0)
      return *at;
  Symbol *s = need(calloc(1, sizeof *s));
  s->name = need(strdup(name));
  *at = s;
  return s;
}
static void relocate(Object *o, int section, size_t offset, Symbol *s) {
  if (o->n_relocs == o->cap_relocs) {
    size_t cap = o->cap_relocs ? 2 * o->cap_relocs : 8;
    o->relocs = need(realloc(o->relocs, cap * sizeof *o->relocs));
    o->cap_relocs = cap;
  }
  o->relocs[o->n_relocs++] = (Reloc){section, offset, s};
}
static void fail(Asm *a, const char *what, const char *word) {
  printf("%s:%d: %s '%s'\n", a->obj->name, a->line, what, word);
  a->errors++;
}
static Macro *find_macro(const Asm *a, const char *name) {
  for (Macro *m = a->macros; m; m = m->next)
    if (strcmp(m->name, name) == 0)
      return m;
  return NULL;
}
static int words_of(char *line, char *words[], int most) {
  int n = 0;
  char *comment = strchr(line, ';');
  if (comment)
    *comment = '\0';
  for (char *w = strtok(line, " \t,"); w && n < most; w = strtok(NULL, " \t,"))
    words[n++] = w;
  return n;
}
static void operand(Asm *a, const char *w) {
  Buf *b = &a->obj->sections[a->section];
  char *end;
  long v = strtol(w, &end, 0);
  if (*end == '\0' && end != w) {
    put32(b, (uint32_t)v);
    return;
  }
  const int first = toupper((unsigned char)*w);
  if ((first < 'A' || first > 'Z') && *w != '_') {
    fail(a, "bad operand", w);
    return;
  }
  relocate(a->obj, a->section, b->len, symbol(a->obj, w));
  put32(b, 0);
}
static void line(Asm *a, const char *text);
static void expand(Asm *a, const Macro *m, char *args[], int n) {
  if (n != m->n_params) {
    fail(a, "wrong number of arguments for", m->name);
    return;
  }
  if (++a->depth > 8) {
    fail(a, "macros nest too deep at", m->name);
    a->depth--;
    return;
  }
  for (int i = 0; i < m->n_lines; i++) {
    char out[256];
    size_t len = 0;
    const char *p = m->lines[i];
    while (*p && len + 1 < sizeof out) {
      if (*p == '$') {
        size_t k = 1;
        while (isalnum((unsigned char)p[k]))
          k++;
        for (int j = 0; j < n; j++)
          if (strlen(m->params[j]) == k - 1 &&
              strncmp(m->params[j], p + 1, k - 1) == 0)
            len += (size_t)snprintf(out + len, sizeof out - len, "%s", args[j]);
        if (len >= sizeof out)
          len = sizeof out - 1;
        p += k;
      } else
        out[len++] = *p++;
    }
    out[len] = '\0';
    line(a, out);
  }
  a->depth--;
}
static void line(Asm *a, const char *text) {
  if (a->open) {
    Macro *m = a->open;
    while (isspace((unsigned char)*text))
      text++;
    if (strcmp(text, ".end") == 0) {
      a->open = NULL;
      return;
    }
    if (m->n_lines == m->cap_lines) {
      m->cap_lines = m->cap_lines ? 2 * m->cap_lines : 4;
      m->lines =
          need(realloc(m->lines, (size_t)m->cap_lines * sizeof *m->lines));
    }
    m->lines[m->n_lines++] = need(strdup(text));
    return;
  }
  char copy[256], *w[16];
  snprintf(copy, sizeof copy, "%s", text);
  int n = words_of(copy, w, 16);
  if (n == 0)
    return;
  size_t len = strlen(w[0]);
  if (w[0][len - 1] == ':') {
    w[0][len - 1] = '\0';
    Symbol *s = symbol(a->obj, w[0]);
    if (s->defined) {
      fail(a, "defined twice", w[0]);
      return;
    }
    s->defined = true;
    s->section = a->section;
    s->offset = a->obj->sections[a->section].len;
    if (n == 1)
      return;
    fail(a, "a label stands alone", w[1]);
  } else if (strcmp(w[0], ".macro") == 0 && n >= 2) {
    Macro *m = need(calloc(1, sizeof *m));
    m->name = need(strdup(w[1]));
    m->n_params = n - 2;
    if (m->n_params)
      m->params = need(calloc((size_t)m->n_params, sizeof *m->params));
    for (int i = 0; i < m->n_params; i++)
      m->params[i] = need(strdup(w[i + 2]));
    m->next = a->macros;
    a->macros = m;
    a->open = m;
  } else if (strcmp(w[0], ".text") == 0)
    a->section = 0;
  else if (strcmp(w[0], ".data") == 0)
    a->section = 1;
  else if (strcmp(w[0], ".global") == 0 && n == 2)
    symbol(a->obj, w[1])->global = true;
  else if (strcmp(w[0], ".word") == 0)
    for (int i = 1; i < n; i++)
      operand(a, w[i]);
  else {
    for (size_t i = 0; i < sizeof ops / sizeof *ops; i++)
      if (strcmp(ops[i].name, w[0]) == 0) {
        if (n != 1 + ops[i].arg) {
          fail(a, "operands of", w[0]);
          return;
        }
        put(&a->obj->sections[a->section], ops[i].op);
        if (ops[i].arg)
          operand(a, w[1]);
        return;
      }
    const Macro *m = find_macro(a, w[0]);
    if (m)
      expand(a, m, w + 1, n - 1);
    else
      fail(a, "unknown", w[0]);
  }
}
static void macro_free(Macro *m) {
  for (int i = 0; i < m->n_params; i++)
    free(m->params[i]);
  for (int i = 0; i < m->n_lines; i++)
    free(m->lines[i]);
  free(m->params);
  free(m->lines);
  free(m->name);
  free(m);
}
static void object_free(Object *o) {
  while (o->symbols) {
    Symbol *s = o->symbols;
    o->symbols = s->next;
    free(s->name);
    free(s);
  }
  for (int i = 0; i < 2; i++)
    free(o->sections[i].data);
  free(o->relocs);
  free(o->name);
  free(o);
}
static Object *assemble(const char *name, const char *source) {
  Asm a = {.obj = need(calloc(1, sizeof(Object)))};
  a.obj->name = need(strdup(name));
  while (*source) {
    const char *end = strchr(source, '\n');
    size_t n = end ? (size_t)(end - source) : strlen(source);
    char *text = need(strndup(source, n));
    a.line++;
    line(&a, text);
    free(text);
    source += n + (end != NULL);
  }
  while (a.macros) {
    Macro *m = a.macros;
    a.macros = m->next;
    macro_free(m);
  }
  if (a.errors) {
    object_free(a.obj);
    return NULL;
  }
  return a.obj;
}
static const Symbol *resolve(const Object *all, const Object *from,
                             const Symbol *s, const Object **in) {
  if (s->defined) {
    *in = from;
    return s;
  }
  for (const Object *o = all; o; o = o->next)
    for (const Symbol *t = o->symbols; t; t = t->next)
      if (t->global && t->defined && strcmp(t->name, s->name) == 0) {
        *in = o;
        return t;
      }
  return NULL;
}
static size_t base_of(const Object *all, const Object *which, int section) {
  size_t at = 0;
  for (int s = 0; s < 2; s++)
    for (const Object *o = all; o; o = o->next) {
      if (o == which && s == section)
        return at;
      at += o->sections[s].len;
    }
  return at;
}
static bool link_all(const Object *all, Buf *image) {
  bool good = true;
  for (int s = 0; s < 2; s++)
    for (const Object *o = all; o; o = o->next)
      for (size_t i = 0; i < o->sections[s].len; i++)
        put(image, o->sections[s].data[i]);
  for (const Object *o = all; o; o = o->next)
    for (size_t i = 0; i < o->n_relocs; i++) {
      const Reloc *r = &o->relocs[i];
      const Object *in = NULL;
      const Symbol *s = resolve(all, o, r->symbol, &in);
      if (!s) {
        printf("%s: undefined '%s'\n", o->name, r->symbol->name);
        good = false;
        continue;
      }
      uint32_t v = (uint32_t)(base_of(all, in, s->section) + s->offset);
      size_t at = base_of(all, o, r->section) + r->offset;
      for (int k = 0; k < 4; k++)
        image->data[at + (size_t)k] = (uint8_t)(v >> (8 * k));
    }
  return good;
}
static uint32_t get32(const Buf *b, size_t at) {
  uint32_t v = 0;
  if (at + 4 > b->len)
    return 0;
  for (int i = 0; i < 4; i++)
    v |= (uint32_t)b->data[at + (size_t)i] << (8 * i);
  return v;
}
static void run(Buf *m) {
  uint32_t stack[64];
  int sp = 0;
  size_t pc = 0;
  for (int steps = 0; steps < 10000 && pc < m->len; steps++) {
    uint8_t op = m->data[pc++];
    uint32_t arg = 0;
    if (op == OP_PUSH || op == OP_JNZ || op == OP_CALL || op == OP_LOAD ||
        op == OP_STORE) {
      arg = get32(m, pc);
      pc += 4;
    }
    if (sp > 60) {
      puts("stack");
      return;
    }
    switch (op) {
    case OP_HALT:
      putchar('\n');
      return;
    case OP_PUSH:
      stack[sp++] = arg;
      break;
    case OP_ADD:
      if (sp < 2)
        return;
      sp--;
      stack[sp - 1] += stack[sp];
      break;
    case OP_SUB:
      if (sp < 2)
        return;
      sp--;
      stack[sp - 1] -= stack[sp];
      break;
    case OP_DUP:
      if (sp < 1)
        return;
      stack[sp] = stack[sp - 1];
      sp++;
      break;
    case OP_POP:
      if (sp < 1)
        return;
      sp--;
      break;
    case OP_OUT:
      if (sp < 1)
        return;
      printf("%d ", (int)stack[--sp]);
      break;
    case OP_JNZ:
      if (sp < 1)
        return;
      if (stack[--sp])
        pc = arg;
      break;
    case OP_CALL:
      stack[sp++] = (uint32_t)pc;
      pc = arg;
      break;
    case OP_RET:
      if (sp < 1)
        return;
      pc = stack[--sp];
      break;
    case OP_LOAD:
      stack[sp++] = get32(m, arg);
      break;
    case OP_STORE:
      if (sp < 1 || arg + 4 > m->len)
        return;
      sp--;
      for (int i = 0; i < 4; i++)
        m->data[arg + (size_t)i] = (uint8_t)(stack[sp] >> (8 * i));
      break;
    default:
      puts("bad op");
      return;
    }
  }
}
int main(void) {
  static const char *const sources[][2] = {
      {"main.s",
       ".macro repeat count label\n push $count\n$label:\n dup\n out\n push "
       "1\n sub\n dup\n jnz $label\n pop\n.end\n.text\n repeat 5 again\n "
       "repeat 3 more\n call show ; other file\n halt\n"},
      {"lib.s",
       ".global show\n.data\ntotal:\n.word 40\n.text\nshow:\n load total\n "
       "push 2\n add\n store total\n load total\n out\n ret\n"}};
  Object *all = NULL, **tail = &all;
  for (size_t i = 0; i < 2; i++) {
    Object *o = assemble(sources[i][0], sources[i][1]);
    if (o) {
      *tail = o;
      tail = &o->next;
    }
  }
  Buf image = {0};
  if (link_all(all, &image))
    run(&image);
  free(image.data);
  Object *bad = assemble(
      "bad.s",
      "x:\nx:\n push\n nothing 1\n push %\n.macro loop\n loop\n.end\n loop\n");
  printf("%s\n", bad ? "made" : "refused");
  if (bad)
    object_free(bad);
  while (all) {
    Object *o = all;
    all = o->next;
    object_free(o);
  }
  return 0;
}
