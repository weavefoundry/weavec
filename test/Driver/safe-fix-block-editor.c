// RFC 0061 amendment 105 and RFC 0043 amendments 371 and 372: an editor of
// blocks in a list linked both ways. 'doc_take' takes out a node that
// another function found, 'doc_insert' goes on with a node after
// 'b->prev->next = b;', and 'doc_done' takes them all out until there are
// none.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/block.c %t/doc.c %t/editor.c %t/main.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/doc.c --check-prefix=DOC_C
// RUN: FileCheck %s --input-file=%t/sheet.h --check-prefix=SHEET_H
// RUN: %weavec_cc -O1 -fno-weavec %t/block.c %t/doc.c %t/editor.c %t/main.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/block.c %t/doc.c %t/editor.c %t/main.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}made: h2[Hello World] img(x.png 64)[] [one] h2[Hello World]{{$}}
// OUT-NEXT: {{^}}edited: h2[Bye] [one] h2[Hello World]{{$}}
// OUT-NEXT: {{^}}undone: h2[Hello World] img(x.png 64)[] [one]{{$}}
// OUT-NEXT: {{^}}redone: h2[Bye] [one] h2[Hello World]{{$}}
// OUT-NEXT: {{^}}again: *[] h2[Bye] img(x.png 64)[] [one] h2[Hello World]{{$}}
// OUT-NEXT: {{^}}1 0{{$}}
// SHEET_H: block *WEAVEC_OWNED doc_take(doc *d, size_t at);
// SHEET_H: void doc_done(doc *WEAVEC_DROPS d);
// DOC_C: block *WEAVEC_OWNED doc_take(doc *d, size_t at) {
//--- sheet.h
#ifndef SHEET_H
#define SHEET_H
#include <stdbool.h>
#include <stddef.h>
/* A document of blocks with marks, an undo history and a cursor. */
enum block_kind { PARAGRAPH, HEADING, ITEM, IMAGE };
typedef struct span {
  char *text;
  unsigned marks;
  struct span *next;
} span;
typedef struct block {
  enum block_kind kind;
  union {
    int level;
    struct {
      char *url;
      int width;
    } image;
  } of;
  span *spans;
  struct block *prev, *next;
} block;
typedef struct doc {
  block *first, *last;
  size_t count;
} doc;
enum edit_kind { INSERTED, REMOVED, RETEXT };
typedef struct edit {
  enum edit_kind kind;
  size_t at;
  block *removed;
  char *old;
  struct edit *below;
} edit;
typedef struct editor {
  doc doc;
  edit *undo, *redo;
} editor;
block *block_new(enum block_kind kind);
block *block_image(const char *url, int width);
bool block_append(block *b, const char *text, unsigned marks);
void block_free(block *b);
block *block_copy(const block *b);
char *block_text(const block *b);
bool block_set_text(block *b, const char *text);
void doc_insert(doc *d, size_t at, block *b);
block *doc_take(doc *d, size_t at);
block *doc_at(doc *d, size_t at);
void doc_done(doc *d);
bool editor_insert(editor *e, size_t at, block *b);
bool editor_remove(editor *e, size_t at);
bool editor_retext(editor *e, size_t at, const char *text);
bool editor_undo(editor *e);
bool editor_redo(editor *e);
void editor_done(editor *e);
#endif
//--- block.c
#include "sheet.h"
#include <stdlib.h>
#include <string.h>
block *block_new(enum block_kind kind) {
  block *b = calloc(1, sizeof *b);
  if (b)
    b->kind = kind;
  return b;
}
block *block_image(const char *url, int width) {
  block *b = block_new(IMAGE);
  if (!b)
    return NULL;
  b->of.image.url = strdup(url);
  b->of.image.width = width;
  if (!b->of.image.url) {
    block_free(b);
    return NULL;
  }
  return b;
}
bool block_append(block *b, const char *text, unsigned marks) {
  span *s = calloc(1, sizeof *s);
  if (!s)
    return false;
  s->text = strdup(text);
  if (!s->text) {
    free(s);
    return false;
  }
  s->marks = marks;
  span **end = &b->spans;
  while (*end)
    end = &(*end)->next;
  *end = s;
  return true;
}
static void spans_free(span *s) {
  while (s) {
    span *next = s->next;
    free(s->text);
    free(s);
    s = next;
  }
}
void block_free(block *b) {
  if (!b)
    return;
  spans_free(b->spans);
  if (b->kind == IMAGE)
    free(b->of.image.url);
  free(b);
}
block *block_copy(const block *b) {
  block *made = b->kind == IMAGE
                    ? block_image(b->of.image.url, b->of.image.width)
                    : block_new(b->kind);
  if (!made)
    return NULL;
  if (b->kind == HEADING)
    made->of.level = b->of.level;
  for (const span *s = b->spans; s; s = s->next)
    if (!block_append(made, s->text, s->marks)) {
      block_free(made);
      return NULL;
    }
  return made;
}
char *block_text(const block *b) {
  size_t n = 0;
  for (const span *s = b->spans; s; s = s->next)
    n += strlen(s->text);
  char *all = malloc(n + 1);
  if (!all)
    return NULL;
  char *at = all;
  for (const span *s = b->spans; s; s = s->next) {
    size_t length = strlen(s->text);
    memcpy(at, s->text, length);
    at += length;
  }
  *at = 0;
  return all;
}
bool block_set_text(block *b, const char *text) {
  span *old = b->spans;
  b->spans = NULL;
  if (!block_append(b, text, 0)) {
    b->spans = old;
    return false;
  }
  spans_free(old);
  return true;
}
//--- doc.c
#include "sheet.h"
#include <stdlib.h>
block *doc_at(doc *d, size_t at) {
  if (at >= d->count)
    return NULL;
  block *b;
  if (at < d->count / 2) {
    b = d->first;
    while (at-- > 0)
      b = b->next;
  } else {
    b = d->last;
    while (++at < d->count)
      b = b->prev;
  }
  return b;
}
void doc_insert(doc *d, size_t at, block *b) {
  block *next = doc_at(d, at);
  b->next = next;
  b->prev = next ? next->prev : d->last;
  if (b->prev)
    b->prev->next = b;
  else
    d->first = b;
  if (next)
    next->prev = b;
  else
    d->last = b;
  d->count++;
}
block *doc_take(doc *d, size_t at) {
  block *b = doc_at(d, at);
  if (!b)
    return NULL;
  if (b->prev)
    b->prev->next = b->next;
  else
    d->first = b->next;
  if (b->next)
    b->next->prev = b->prev;
  else
    d->last = b->prev;
  b->prev = b->next = NULL;
  d->count--;
  return b;
}
void doc_done(doc *d) {
  block *b;
  while ((b = doc_take(d, 0)))
    block_free(b);
}
//--- editor.c
#include "sheet.h"
#include <stdlib.h>
#include <string.h>
static void edit_free(edit *e) {
  block_free(e->removed);
  free(e->old);
  free(e);
}
static void clear(edit **stack) {
  while (*stack) {
    edit *e = *stack;
    *stack = e->below;
    edit_free(e);
  }
}
static edit *push(edit **stack, enum edit_kind kind, size_t at) {
  edit *e = calloc(1, sizeof *e);
  if (!e)
    return NULL;
  e->kind = kind;
  e->at = at;
  e->below = *stack;
  *stack = e;
  return e;
}
static edit *pop(edit **stack) {
  edit *e = *stack;
  if (e) {
    *stack = e->below;
    e->below = NULL;
  }
  return e;
}
bool editor_insert(editor *e, size_t at, block *b) {
  if (at > e->doc.count || !push(&e->undo, INSERTED, at)) {
    block_free(b);
    return false;
  }
  doc_insert(&e->doc, at, b);
  clear(&e->redo);
  return true;
}
bool editor_remove(editor *e, size_t at) {
  if (at >= e->doc.count)
    return false;
  edit *step = push(&e->undo, REMOVED, at);
  if (!step)
    return false;
  step->removed = doc_take(&e->doc, at);
  clear(&e->redo);
  return true;
}
bool editor_retext(editor *e, size_t at, const char *text) {
  block *b = doc_at(&e->doc, at);
  if (!b)
    return false;
  char *old = block_text(b);
  if (!old || !block_set_text(b, text)) {
    free(old);
    return false;
  }
  edit *step = push(&e->undo, RETEXT, at);
  if (!step) {
    free(old);
    return false;
  }
  step->old = old;
  clear(&e->redo);
  return true;
}
/* Does the opposite of `step`, and makes it the opposite. */
static bool reverse(editor *e, edit *step) {
  switch (step->kind) {
  case INSERTED:
    if (step->removed)
      return false;
    step->removed = doc_take(&e->doc, step->at);
    step->kind = REMOVED;
    return true;
  case REMOVED:
    doc_insert(&e->doc, step->at, step->removed);
    step->removed = NULL;
    step->kind = INSERTED;
    return true;
  case RETEXT: {
    block *b = doc_at(&e->doc, step->at);
    char *now = b ? block_text(b) : NULL;
    if (!now)
      return false;
    if (!block_set_text(b, step->old)) {
      free(now);
      return false;
    }
    free(step->old);
    step->old = now;
    return true;
  }
  }
  return false;
}
static bool move(editor *e, edit **from, edit **to) {
  edit *step = pop(from);
  if (!step)
    return false;
  if (!reverse(e, step)) {
    edit_free(step);
    return false;
  }
  step->below = *to;
  *to = step;
  return true;
}
bool editor_undo(editor *e) { return move(e, &e->undo, &e->redo); }
bool editor_redo(editor *e) { return move(e, &e->redo, &e->undo); }
void editor_done(editor *e) {
  doc_done(&e->doc);
  clear(&e->undo);
  clear(&e->redo);
}
//--- main.c
#include "sheet.h"
#include <stdio.h>
#include <stdlib.h>
static void show(const editor *e, const char *when) {
  printf("%s:", when);
  for (const block *b = e->doc.first; b; b = b->next) {
    char *text = block_text(b);
    switch (b->kind) {
    case PARAGRAPH:
      printf(" [%s]", text ? text : "?");
      break;
    case HEADING:
      printf(" h%d[%s]", b->of.level, text ? text : "?");
      break;
    case ITEM:
      printf(" *[%s]", text ? text : "?");
      break;
    case IMAGE:
      printf(" img(%s %d)[%s]", b->of.image.url, b->of.image.width,
             text ? text : "?");
      break;
    }
    free(text);
  }
  printf("\n");
}
static block *paragraph(const char *text) {
  block *b = block_new(PARAGRAPH);
  if (!b || !block_append(b, text, 0))
    abort();
  return b;
}
int main(void) {
  editor e = {0};
  block *title = block_new(HEADING);
  if (!title)
    return 1;
  title->of.level = 2;
  bool ok = block_append(title, "Hello ", 0) && block_append(title, "World", 1);
  ok = editor_insert(&e, 0, title) && ok;
  ok = editor_insert(&e, 1, paragraph("one")) && ok;
  ok = editor_insert(&e, 1, block_image("x.png", 64)) && ok;
  ok = editor_insert(&e, 3, block_copy(doc_at(&e.doc, 0))) && ok;
  ok = !editor_insert(&e, 9, paragraph("nowhere")) && ok;
  show(&e, "made");
  ok = editor_retext(&e, 0, "Bye") && ok;
  ok = editor_remove(&e, 1) && ok;
  show(&e, "edited");
  for (int i = 0; i < 3; i++)
    ok = editor_undo(&e) && ok;
  show(&e, "undone");
  while (editor_redo(&e))
    ;
  show(&e, "redone");
  ok = editor_undo(&e) && ok;
  ok = editor_insert(&e, 0, block_new(ITEM)) && ok;
  ok = !editor_redo(&e) && ok;
  show(&e, "again");
  editor_done(&e);
  printf("%d %zu\n", ok, e.doc.count);
  return 0;
}
