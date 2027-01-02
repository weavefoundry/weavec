// The copies as Darwin's <string.h> has them: macros that ask for the size of
// what they write.
#include_next <string.h>
#ifndef __cplusplus
#undef memcpy
#undef memmove
#undef memset
#define memcpy(d, ...) __builtin___memcpy_chk(d, __VA_ARGS__, __builtin_object_size(d, 0))
#define memmove(d, ...) __builtin___memmove_chk(d, __VA_ARGS__, __builtin_object_size(d, 0))
#define memset(d, ...) __builtin___memset_chk(d, __VA_ARGS__, __builtin_object_size(d, 0))
#endif
