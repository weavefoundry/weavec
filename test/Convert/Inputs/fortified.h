// The calls that macOS's headers make of the C library's functions, which know
// the size of what they write to (`secure/_string.h`, `secure/_stdio.h`).
#ifndef FORTIFIED_H
#define FORTIFIED_H
#include <stdio.h>
#include <string.h>
#undef memcpy
#undef memmove
#undef memset
#undef strcpy
#undef strncpy
#undef strcat
#undef strncat
#undef sprintf
#undef snprintf
#define FORTIFIED_SIZE(to) __builtin_object_size(to, 0)
#define FORTIFIED_STRING(to) __builtin_object_size(to, 1)
#define memcpy(to, from, n)                                                    \
  __builtin___memcpy_chk(to, from, n, FORTIFIED_SIZE(to))
#define memmove(to, from, n)                                                   \
  __builtin___memmove_chk(to, from, n, FORTIFIED_SIZE(to))
#define memset(to, value, n)                                                   \
  __builtin___memset_chk(to, value, n, FORTIFIED_SIZE(to))
#define strcpy(to, from)                                                       \
  __builtin___strcpy_chk(to, from, FORTIFIED_STRING(to))
#define strncpy(to, from, n)                                                   \
  __builtin___strncpy_chk(to, from, n, FORTIFIED_STRING(to))
#define strcat(to, from)                                                       \
  __builtin___strcat_chk(to, from, FORTIFIED_STRING(to))
#define strncat(to, from, n)                                                   \
  __builtin___strncat_chk(to, from, n, FORTIFIED_STRING(to))
#define sprintf(to, ...)                                                       \
  __builtin___sprintf_chk(to, 0, FORTIFIED_STRING(to), __VA_ARGS__)
#define snprintf(to, n, ...)                                                   \
  __builtin___snprintf_chk(to, n, 0, FORTIFIED_STRING(to), __VA_ARGS__)
#endif
