// RFC 0035 amendment 16: a vector instruction of the processor that LLVM has
// no load or store for accesses what its arguments say, and is guarded as they
// are.
//
// RUN: rm -rf %t && mkdir %t
// RUN: %weavec_cc -O0 %s -o %t/guarded0
// RUN: %weavec_cc -O2 %s -o %t/guarded2
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t/safe
// RUN: %t/guarded0 2 | FileCheck --check-prefix=FINE %s
// RUN: %t/guarded2 2 | FileCheck --check-prefix=FINE %s
// RUN: %t/safe 2 | FileCheck --check-prefix=FINE %s
// RUN: not --crash %t/guarded0 1 2>&1 | FileCheck --check-prefix=GUARD %s
// RUN: not --crash %t/guarded2 1 2>&1 | FileCheck --check-prefix=GUARD %s
// RUN: not --crash %t/safe 1 2>&1 | FileCheck --check-prefix=BOUND %s

#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

// Writes 32 bytes, half of which the mask or the number of vectors selects.
#if defined(__x86_64__)
#include <emmintrin.h>
__attribute__((noinline)) static void
fill(unsigned char *WEAVEC_COUNTED_BY(size) bytes, size_t size) {
  (void)size;
  __m128i ones = _mm_set1_epi8(1);
  __m128i sign = _mm_set1_epi8((char)-128);
  _mm_maskmoveu_si128(ones, sign, (char *)bytes);
  _mm_maskmoveu_si128(ones, sign, (char *)bytes + 16);
  // (Nothing is selected.)
  _mm_maskmoveu_si128(ones, ones, (char *)bytes + 1000);
}
#elif defined(__aarch64__)
#include <arm_neon.h>
__attribute__((noinline)) static void
fill(unsigned char *WEAVEC_COUNTED_BY(size) bytes, size_t size) {
  (void)size;
  uint8x16x2_t ones = {{vdupq_n_u8(1), vdupq_n_u8(1)}};
  vst2q_u8(bytes, ones);
}
#else
#error "no vectors for this processor"
#endif

int main(int argc, char *WEAVEC_NULL_TERMINATED *WEAVEC_COUNTED_BY(argc) argv) {
  size_t size = argc > 1 ? (size_t)atoi(argv[1]) * 16 : 0;
  unsigned char *WEAVEC_OWNED WEAVEC_COUNTED_BY(size) bytes = malloc(size);
  if (bytes == NULL)
    return 1;
  // GUARD: weavec: heap-buffer-overflow at {{.*}}vector-instructions.c:{{.*}}: write of
  // BOUND: weavec: pointer-out-of-bounds at {{.*}}vector-instructions.c:{{.*}}: write of
  fill(bytes, size);
  int sum = 0;
  for (size_t i = 0; i < size; i++)
    sum += bytes[i];
  // FINE: 32
  printf("%d\n", sum);
  free(bytes);
  return 0;
}
