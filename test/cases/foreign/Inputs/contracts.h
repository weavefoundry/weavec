// The contracts of Inputs/lib.h (RFC 0057 §3).
#ifndef CASES_FOREIGN_CONTRACTS_H
#define CASES_FOREIGN_CONTRACTS_H
#include "lib.h"
#include <weavec.h>

WEAVEC_FOREIGN int lib_fill(char *WEAVEC_COUNTED_BY(n) out, size_t n);
WEAVEC_FOREIGN int lib_fill_past(char *WEAVEC_COUNTED_BY(n) out, size_t n, size_t extra);
WEAVEC_FOREIGN int lib_pack(unsigned char *WEAVEC_COUNTED_BY(*out_len) out, unsigned long *out_len,
                            const unsigned char *WEAVEC_COUNTED_BY(in_len) in, unsigned long in_len);
WEAVEC_FOREIGN char *WEAVEC_COUNTED_BY(n) WEAVEC_OWNED lib_block(size_t n, int honest);
WEAVEC_FOREIGN_FIELD(struct lib_record, data, WEAVEC_COUNTED_BY(len) WEAVEC_OWNED);
WEAVEC_FOREIGN void lib_record_make(struct lib_record *record, size_t n);
WEAVEC_FOREIGN int lib_fill_to(char *WEAVEC_ENDED_BY(end) begin, char *end);
#endif
