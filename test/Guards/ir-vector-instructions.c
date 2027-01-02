// RFC 0035 amendment 16: what each vector instruction of x86-64 and of Arm
// accesses, by its lanes or the bytes of its vectors.
//
// RUN: %weavec_cc --target=x86_64-unknown-linux-gnu -mavx2 -mavx512f -mavx512vl -nostdlibinc -D__MM_MALLOC_H -O1 -S -emit-llvm %s -o - | FileCheck --check-prefix=X86 %s
// RUN: %weavec_cc --target=aarch64-unknown-linux-gnu -nostdlibinc -O1 -S -emit-llvm %s -o - | FileCheck --check-prefix=ARM %s

#ifdef __x86_64__
#include <immintrin.h>

// X86-LABEL: define {{.*}}@unaligned(
// X86: call {{.*}}@__weavec_rt_guard(i64 {{[^,]+}}, i64 32,
__m256i unaligned(const __m256i *p) { return _mm256_lddqu_si256(p); }

// A lane that the mask does not select is not accessed.
// X86-LABEL: define {{.*}}@masked(
// X86-COUNT-8: icmp slt i32 %{{[^,]+}}, 0
// X86: call <8 x i32> @llvm.x86.avx2.maskload.d.256(
__m256i masked(const int *p, __m256i mask) {
  return _mm256_maskload_epi32(p, mask);
}

// X86-LABEL: define {{.*}}@store(
// X86-COUNT-4: call {{.*}}@__weavec_rt_range{{[a-z_]*}}(
// X86: call void @llvm.x86.avx2.maskstore.q.256(
void store(long long *p, __m256i mask, __m256i value) {
  _mm256_maskstore_epi64(p, mask, value);
}

// X86-LABEL: define {{.*}}@gather(
// X86-COUNT-4: call {{.*}}@__weavec_rt_{{guard|jump}}(i64 {{[^,]+}}, i64 8,
// X86: call <4 x double> @llvm.x86.avx2.gather.d.pd.256(
__m256d gather(const double *p, __m128i indexes) {
  return _mm256_i32gather_pd(p, indexes, 8);
}

// X86-LABEL: define {{.*}}@scatter(
// X86: call {{.*}}@__weavec_rt_{{guard|jump}}(
// X86: call void @llvm.x86.avx512.mask.scatter.dps.512(
void scatter(float *p, __m512i indexes, __m512 values) {
  _mm512_i32scatter_ps(p, indexes, values, 4);
}

#else
#include <arm_neon.h>

// ARM-LABEL: define {{.*}}@three(
// ARM: call {{.*}}@__weavec_rt_guard{{[a-z_]*}}(i64 {{[^,]+}}, i64 48,
// ARM: call {{.*}}@llvm.aarch64.neon.ld3.v16i8.p0(
uint8x16x3_t three(const unsigned char *p) { return vld3q_u8(p); }

// ARM-LABEL: define {{.*}}@four(
// ARM: call {{.*}}@__weavec_rt_guard{{[a-z_]*}}(i64 {{[^,]+}}, i64 64,
// ARM: call {{.*}}@llvm.aarch64.neon.ld1x4.v16i8.p0(
uint8x16x4_t four(const unsigned char *p) { return vld1q_u8_x4(p); }

// One element of each vector.
// ARM-LABEL: define {{.*}}@lane(
// ARM: call {{.*}}@__weavec_rt_guard{{[a-z_]*}}(i64 {{[^,]+}}, i64 8,
// ARM: call void @llvm.aarch64.neon.st2lane.v4i32.p0(
void lane(int *p, int32x4x2_t values) { vst2q_lane_s32(p, values, 1); }

// ARM-LABEL: define {{.*}}@each(
// ARM: call {{.*}}@__weavec_rt_guard{{[a-z_]*}}(i64 {{[^,]+}}, i64 6,
// ARM: call {{.*}}@llvm.aarch64.neon.ld3r.v8i16.p0(
int16x8x3_t each(const short *p) { return vld3q_dup_s16(p); }

// Of scalable vectors, what the predicate selects, first to last.
// ARM-LABEL: define {{.*}}@scalable(
// ARM: call i64 @llvm.experimental.cttz.elts.i64.nxv8i1(
// ARM: call {{.*}}@__weavec_rt_range{{[a-z_]*}}(
// ARM: call {{.*}}@llvm.aarch64.sve.ld3.sret.nxv8i16.p0(
#include <arm_sve.h>
__attribute__((target("sve"))) svuint16x3_t scalable(const unsigned short *p,
                                                     svbool_t lanes) {
  return svld3_u16(lanes, p);
}
#endif
