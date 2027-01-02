// RFC 0061 amendments 22, 24, 25 and 27: fixes that rest on what another file
// of the project shows: that a function keeps nothing, that one initializes
// what it is given, and that every object of a type was initialized.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix . -- -std=gnu11 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=MAIN < %t/main.c
// RUN: FileCheck %s --check-prefix=WRITER < %t/writer.c
// RUN: cd %t && %weavec check . -- -std=gnu11 | FileCheck %s --check-prefix=CHECK
// Without the other files they are choices.
// RUN: rm -rf %t.one && split-file %s %t.one
// RUN: cd %t.one && %weavec fix main.c -- -std=gnu11 | FileCheck %s --check-prefix=ONE
// RUN: FileCheck %s --check-prefix=NOTHING < %t.one/main.c
// FIX: weavec: fix: nothing is left
// ONE: with a choice or a withdrawn fix
// CHECK: weavec: no errors
//
// MAIN: puts("bad");
// MAIN-NEXT: free(bytes);
// MAIN-NEXT: return 1;
// NOTHING: puts("bad");
// NOTHING-NEXT: return 1;
//
// WRITER: if (buffer_put(&w->out, '#') < 0) {
// WRITER-NEXT: buffer_free(&w->out);
// WRITER-NEXT: free(w);
// WRITER: writer_name(
// WRITER-NEXT: free(w->name);
// WRITER-NEXT: w->name = strdup(name);
// WRITER: *bytes = w->out.data;
// WRITER-NEXT: w->out.data = NULL;
// WRITER-NEXT: buffer_init(&w->out);
//--- buffer.h
#ifndef BUFFER_H
#define BUFFER_H
#include <stddef.h>
struct buffer {
  char *data;
  size_t length;
};
void buffer_init(struct buffer *b);
void buffer_free(struct buffer *b);
int buffer_put(struct buffer *b, char c);
#endif
//--- writer.h
#ifndef WRITER_H
#define WRITER_H
#include "buffer.h"
struct writer {
  struct buffer out;
  char *name;
};
struct writer *writer_new(void);
void writer_free(struct writer *w);
int writer_name(struct writer *w, const char *name);
int writer_put(struct writer *w, char c);
size_t writer_finish(struct writer *w, char **bytes);
int count(const char *bytes, size_t n, char c);
#endif
//--- buffer.c
#include "buffer.h"
#include <stdlib.h>
void buffer_init(struct buffer *b) {
  b->data = NULL;
  b->length = 0;
}
void buffer_free(struct buffer *b) {
  free(b->data);
  buffer_init(b);
}
int buffer_put(struct buffer *b, char c) {
  char *data = realloc(b->data, b->length + 1);
  if (!data)
    return -1;
  data[b->length++] = c;
  b->data = data;
  return 0;
}
//--- writer.c
#include "writer.h"
#include <stdlib.h>
#include <string.h>
struct writer *writer_new(void) {
  struct writer *w = calloc(1, sizeof(struct writer));
  if (!w)
    return NULL;
  buffer_init(&w->out);
  if (buffer_put(&w->out, '#') < 0) {
    free(w);
    return NULL;
  }
  return w;
}
void writer_free(struct writer *w) {
  if (!w)
    return;
  free(w->name);
  buffer_free(&w->out);
  free(w);
}
int writer_name(struct writer *w, const char *name) {
  w->name = strdup(name);
  return w->name ? 0 : -1;
}
int writer_put(struct writer *w, char c) { return buffer_put(&w->out, c); }
size_t writer_finish(struct writer *w, char **bytes) {
  size_t length = w->out.length;
  *bytes = w->out.data;
  buffer_init(&w->out);
  writer_free(w);
  return length;
}
int count(const char *bytes, size_t n, char c) {
  int found = 0;
  for (size_t i = 0; i < n; i++)
    found += bytes[i] == c;
  return found;
}
//--- main.c
#include "writer.h"
#include <stdio.h>
#include <stdlib.h>
int main(void) {
  struct writer *w = writer_new();
  if (!w)
    return 1;
  writer_name(w, "out");
  for (const char *s = "abcabc"; *s; s++)
    writer_put(w, *s);
  char *bytes = NULL;
  size_t n = writer_finish(w, &bytes);
  if (count(bytes, n, 'a') != 2) {
    puts("bad");
    return 1;
  }
  puts("good");
  free(bytes);
  return 0;
}
