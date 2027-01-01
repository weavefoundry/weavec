// RFC 0061 amendments 74 and 75: what `weavec fix` writes does not change what
// the program does. A release through a function of another file, which may take
// no null, is under a test; a function that puts one list at the end of another
// empties neither; and a block that goes into a list in braces (`struct block
// one = {made, made};`) is not released beside it.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/input.c %t/parser.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/input.c
// RUN: %weavec_cc -O1 -fno-weavec %t/input.c %t/parser.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/input.c %t/parser.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}a c -1{{$}}
// OUT-NEXT: {{^}}10 20 21 30 31 32 {{$}}

// CHECK-LABEL: void input_set(
// CHECK: if (in->parser) parser_free(in->parser);
// CHECK-NEXT: in->parser = p;
// CHECK-NOT: first) abort();
// CHECK-LABEL: static void expand(
// CHECK-NOT: op_free(made)
// CHECK-LABEL: int main(
//--- parser.h
struct parser;
struct parser *parser_new(const char *text);
int parser_next(struct parser *p);
void parser_free(struct parser *p);
//--- parser.c
#include <stdlib.h>
#include <string.h>
#include "parser.h"
struct parser { char *text; size_t at; };
struct parser *parser_new(const char *text) {
  struct parser *p = calloc(1, sizeof *p);
  if (!p) abort();
  p->text = strdup(text);
  return p;
}
int parser_next(struct parser *p) {
  return p->text[p->at] ? p->text[p->at++] : -1;
}
void parser_free(struct parser *p) {
  free(p->text);
  free(p);
}
//--- input.c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "parser.h"
struct input { int lines; struct parser *parser; };
struct input *input_new(void) {
  struct input *in = calloc(1, sizeof *in);
  if (!in) abort();
  return in;
}
// The first time there is no parser, and `parser_free` takes no null.
void input_set(struct input *in, struct parser *p) {
  if (in->lines > 100) return;
  in->parser = p;
}
int input_next(struct input *in) { return in->parser ? parser_next(in->parser) : -1; }
void input_free(struct input *in) {
  if (in->parser) parser_free(in->parser);
  free(in);
}
struct op { int code; struct op *next; };
struct block { struct op *first, *last; };
static struct op *op_new(int code) {
  struct op *o = calloc(1, sizeof *o);
  if (!o) abort();
  o->code = code;
  return o;
}
static void op_free(struct op *o) { free(o); }
// Puts the ops of `b` at the end of `a`.
static void append(struct block *a, struct block *b) {
  if (!b->first) return;
  if (a->last) a->last->next = b->first;
  else a->first = b->first;
  a->last = b->last;
  b->first = b->last = NULL;
}
static struct op *take(struct block *b) {
  struct op *o = b->first;
  if (!o) return NULL;
  b->first = o->next;
  if (!b->first) b->last = NULL;
  o->next = NULL;
  return o;
}
static void expand(struct block *code) {
  struct block out = {0};
  struct op *o;
  while ((o = take(code))) {
    struct block part = {0};
    for (int i = 0; i < o->code; i++) {
      struct op *made = op_new(o->code * 10 + i);
      struct block one = {made, made};
      append(&part, &one);
    }
    op_free(o);
    append(&out, &part);
  }
  *code = out;
}
int main(void) {
  struct input *in = input_new();
  input_set(in, parser_new("ab"));
  int a = input_next(in);
  input_set(in, parser_new("c"));
  int c = input_next(in);
  printf("%c %c %d\n", a, c, input_next(in));
  input_free(in);
  struct block code = {0};
  for (int i = 1; i <= 3; i++) {
    struct op *o = op_new(i);
    struct block one = {o, o};
    append(&code, &one);
  }
  expand(&code);
  for (struct op *o; (o = take(&code));) { printf("%d ", o->code); op_free(o); }
  printf("\n");
}
