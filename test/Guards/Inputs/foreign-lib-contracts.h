// The contracts of foreign-lib.h (RFC 0057 §3), in a header of their own:
// a unit includes it, or the build names it with -fweavec-contracts=.
#ifndef FOREIGN_LIB_CONTRACTS_H
#define FOREIGN_LIB_CONTRACTS_H
#include "foreign-lib.h"
#include <weavec.h>

WEAVEC_FOREIGN int lib_fill(char *WEAVEC_COUNTED_BY(n) out, size_t n);
WEAVEC_FOREIGN int lib_fill_past(char *WEAVEC_COUNTED_BY(n) out, size_t n, size_t extra);
WEAVEC_FOREIGN int lib_pack(unsigned char *WEAVEC_COUNTED_BY(*out_len) out, unsigned long *out_len,
                            const unsigned char *WEAVEC_COUNTED_BY(in_len) in, unsigned long in_len);
WEAVEC_FOREIGN size_t lib_measure(const char *WEAVEC_NULL_TERMINATED text);
WEAVEC_FOREIGN char *WEAVEC_COUNTED_BY(n) WEAVEC_OWNED lib_block(size_t n, int honest);
WEAVEC_FOREIGN_FIELD(struct lib_record, data, WEAVEC_COUNTED_BY(len) WEAVEC_OWNED);
WEAVEC_FOREIGN void lib_record_make(struct lib_record *record, size_t n);
WEAVEC_FOREIGN size_t lib_sum_past(const char *WEAVEC_COUNTED_BY(n) in, size_t n, size_t extra);
WEAVEC_FOREIGN int lib_fill_to(char *WEAVEC_ENDED_BY(end) begin, char *end);
WEAVEC_FOREIGN_FIELD(struct lib_slice, data, WEAVEC_COUNTED_BY(len));
WEAVEC_FOREIGN int lib_slice_sum(const struct lib_slice *slice);
#endif
