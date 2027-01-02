// The declarations of fix-format.c's input: its callers see these.
#include <stdarg.h>
#include <stddef.h>
struct text {
  char *data;
  size_t used, size;
};
void append(struct text *t, const char *format, ...);
void message(const char *format, va_list arguments);
