// SPDX-License-Identifier: MIT
#include <immintrin.h>

#include "core/kernels_impl.hpp"

namespace deblends {
namespace {

struct Avx2 {
  static constexpr int kLanes = 8;
  using I = __m256i;
  using F = __m256;
  static I set(int32_t v) { return _mm256_set1_epi32(v); }
  static I load(const uint8_t* p) { return _mm256_cvtepu8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(p))); }
  static I load(const uint16_t* p) { return _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p))); }
  static I load(const int32_t* p) { return _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p)); }
  static __m128i pack(I v) { return _mm_packus_epi32(_mm256_castsi256_si128(v), _mm256_extracti128_si256(v, 1)); }
  static void store(uint16_t* p, I v) { _mm_storeu_si128(reinterpret_cast<__m128i*>(p), pack(v)); }
  static void store(uint8_t* p, I v) {
    const __m128i s = pack(v);
    _mm_storel_epi64(reinterpret_cast<__m128i*>(p), _mm_packus_epi16(s, s));
  }
  static void store(int32_t* p, I v) { _mm256_storeu_si256(reinterpret_cast<__m256i*>(p), v); }
  static I add(I a, I b) { return _mm256_add_epi32(a, b); }
  static I sub(I a, I b) { return _mm256_sub_epi32(a, b); }
  static I mul(I a, I b) { return _mm256_mullo_epi32(a, b); }
  static I low(I a, I b) { return _mm256_min_epi32(a, b); }
  static I high(I a, I b) { return _mm256_max_epi32(a, b); }
  template <int N>
  static I left(I a) { return _mm256_slli_epi32(a, N); }
  template <int N>
  static I right(I a) { return _mm256_srai_epi32(a, N); }
  static I rightBits(I a, int n) { return _mm256_srl_epi32(a, _mm_cvtsi32_si128(n)); }
  static I leftBits(I a, int n) { return _mm256_sll_epi32(a, _mm_cvtsi32_si128(n)); }
  static I greater(I a, I b) { return _mm256_cmpgt_epi32(a, b); }
  static I equal(I a, I b) { return _mm256_cmpeq_epi32(a, b); }
  static I both(I a, I b) { return _mm256_and_si256(a, b); }
  static I either(I a, I b) { return _mm256_or_si256(a, b); }
  static I pick(I mask, I a, I b) { return _mm256_blendv_epi8(b, a, mask); }
  static F setF(float v) { return _mm256_set1_ps(v); }
  static F loadF(const float* p) { return _mm256_loadu_ps(p); }
  static void storeF(float* p, F v) { _mm256_storeu_ps(p, v); }
  static F toF(I v) { return _mm256_cvtepi32_ps(v); }
  static I nearest(F v) {
    const __m256 shift = _mm256_set1_ps(8388608.0F);
    return _mm256_cvttps_epi32(_mm256_sub_ps(_mm256_add_ps(v, shift), shift));
  }
  static F addF(F a, F b) { return _mm256_add_ps(a, b); }
  static F mulF(F a, F b) { return _mm256_mul_ps(a, b); }
  static F divF(F a, F b) { return _mm256_div_ps(a, b); }
  static F lowF(F a, F b) { return _mm256_min_ps(a, b); }
  static F highF(F a, F b) { return _mm256_max_ps(a, b); }

  template <typename T>
  struct Native {
    static constexpr int kLanes = 32 / static_cast<int>(sizeof(T));
    static constexpr bool kBytes = sizeof(T) == 1;
    using R = __m256i;
    static R load(const T* p) { return _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p)); }
    static void store(T* p, R v) { _mm256_storeu_si256(reinterpret_cast<__m256i*>(p), v); }
    static R low(R a, R b) {
      if constexpr (kBytes) return _mm256_min_epu8(a, b);
      else return _mm256_min_epu16(a, b);
    }
    static R high(R a, R b) {
      if constexpr (kBytes) return _mm256_max_epu8(a, b);
      else return _mm256_max_epu16(a, b);
    }
    static R mean(R a, R b) {
      if constexpr (kBytes) return _mm256_avg_epu8(a, b);
      else return _mm256_avg_epu16(a, b);
    }
  };
};

}  // namespace

extern const Kernels kKernelsAvx2;
constexpr Kernels kTable = makeKernels<Avx2>("AVX2");
const Kernels kKernelsAvx2 = kTable;
}  // namespace deblends
