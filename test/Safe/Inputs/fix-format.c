// The input of fix-format.c: what weavec fix edits.
#include "fix-format.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Measured with one pass over the arguments, written with another.
void append(struct text *t, const char *format, ...) {
  va_list arguments;
  va_start(arguments, format);
  int n = vsnprintf(NULL, 0, format, arguments);
  va_end(arguments);
  if (n < 0)
    return;
  if (t->size - t->used < (size_t)n + 1) {
    size_t size = (t->used + (size_t)n + 1) * 2;
    char *data = realloc(t->data, size);
    if (data == NULL)
      abort();
    t->data = data;
    t->size = size;
  }
  va_start(arguments, format);
  vsnprintf(t->data + t->used, t->size - t->used, format, arguments);
  va_end(arguments);
  t->used += (size_t)n;
}

void message(const char *format, va_list arguments) {
  vprintf(format, arguments);
}

static void say(const char *format, ...) {
  va_list arguments;
  va_start(arguments, format);
  message(format, arguments);
  va_end(arguments);
}

int main(void) {
  struct text t = {0};
  append(&t, "%s", "hello");
  append(&t, " %d-%c", 42, 'x');
  say("%s, %zu bytes\n", t.data, t.used);
  free(t.data);
  return 0;
}
