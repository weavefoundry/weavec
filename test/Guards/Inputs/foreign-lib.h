// A library WeaveC did not compile (the tests build foreign-lib.c with
// -fno-weavec): its own header, with no annotation.
#ifndef FOREIGN_LIB_H
#define FOREIGN_LIB_H
#include <stddef.h>

struct lib_record { char *data; size_t len; };

// Writes `n` bytes of `out`.
int lib_fill(char *out, size_t n);
// Writes `n` + `extra` bytes of `out`: more than it says when extra > 0.
int lib_fill_past(char *out, size_t n, size_t extra);
// Writes at most `*out_len` bytes of `out`, and how many into `*out_len`.
int lib_pack(unsigned char *out, unsigned long *out_len, const unsigned char *in, unsigned long in_len);
// Reads the string `text`.
size_t lib_measure(const char *text);
// A block of `n` bytes the caller frees; `honest` zero returns half of it.
char *lib_block(size_t n, int honest);
// Fills `record` with a block of `n` bytes the caller frees.
void lib_record_make(struct lib_record *record, size_t n);
// Sums n bytes, then (wrongly, for its `const`) clears `extra` bytes after them.
size_t lib_sum_past(const char *in, size_t n, size_t extra);
// Writes the bytes from `begin` to `end`.
int lib_fill_to(char *begin, char *end);
// Sums the `len` bytes at `data`.
struct lib_slice { const char *data; int len; };
int lib_slice_sum(const struct lib_slice *slice);
#endif
