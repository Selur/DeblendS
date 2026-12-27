// SPDX-License-Identifier: MIT
// AVX-512 F, BW and DQ
#include <immintrin.h>

#include "core/kernels_impl.hpp"

namespace deblends {
namespace {

struct Avx512 {
  static constexpr int kLanes = 16;
  using I = __m512i;
  using F = __m512;
  static I set(int32_t v) { return _mm512_set1_epi32(v); }
  static I load(const uint8_t* p) { return _mm512_cvtepu8_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p))); }
  static I load(const uint16_t* p) { return _mm512_cvtepu16_epi32(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(p))); }
  static I load(const int32_t* p) { return _mm512_loadu_si512(p); }
  static void store(uint16_t* p, I v) { _mm256_storeu_si256(reinterpret_cast<__m256i*>(p), _mm512_cvtepi32_epi16(v)); }
  static void store(uint8_t* p, I v) { _mm_storeu_si128(reinterpret_cast<__m128i*>(p), _mm512_cvtepi32_epi8(v)); }
  static void store(int32_t* p, I v) { _mm512_storeu_si512(p, v); }
  static I add(I a, I b) { return _mm512_add_epi32(a, b); }
  static I sub(I a, I b) { return _mm512_sub_epi32(a, b); }
  static I mul(I a, I b) { return _mm512_mullo_epi32(a, b); }
  static I low(I a, I b) { return _mm512_min_epi32(a, b); }
  static I high(I a, I b) { return _mm512_max_epi32(a, b); }
  template <int N>
  static I left(I a) { return _mm512_slli_epi32(a, N); }
  template <int N>
  static I right(I a) { return _mm512_srai_epi32(a, N); }
  static I rightBits(I a, int n) { return _mm512_srl_epi32(a, _mm_cvtsi32_si128(n)); }
  static I leftBits(I a, int n) { return _mm512_sll_epi32(a, _mm_cvtsi32_si128(n)); }
  static I greater(I a, I b) { return _mm512_movm_epi32(_mm512_cmpgt_epi32_mask(a, b)); }
  static I equal(I a, I b) { return _mm512_movm_epi32(_mm512_cmpeq_epi32_mask(a, b)); }
  static I both(I a, I b) { return _mm512_and_si512(a, b); }
  static I either(I a, I b) { return _mm512_or_si512(a, b); }
  static I pick(I mask, I a, I b) { return _mm512_ternarylogic_epi32(mask, a, b, 0xCA); }
  static F setF(float v) { return _mm512_set1_ps(v); }
  static F loadF(const float* p) { return _mm512_loadu_ps(p); }
  static void storeF(float* p, F v) { _mm512_storeu_ps(p, v); }
  static F toF(I v) { return _mm512_cvtepi32_ps(v); }
  static I nearest(F v) {
    const __m512 shift = _mm512_set1_ps(8388608.0F);
    return _mm512_cvttps_epi32(_mm512_sub_ps(_mm512_add_ps(v, shift), shift));
  }
  static F addF(F a, F b) { return _mm512_add_ps(a, b); }
  static F mulF(F a, F b) { return _mm512_mul_ps(a, b); }
  static F divF(F a, F b) { return _mm512_div_ps(a, b); }
  static F lowF(F a, F b) { return _mm512_min_ps(a, b); }
  static F highF(F a, F b) { return _mm512_max_ps(a, b); }

  template <typename T>
  struct Native {
    static constexpr int kLanes = 64 / static_cast<int>(sizeof(T));
    static constexpr bool kBytes = sizeof(T) == 1;
    using R = __m512i;
    static R load(const T* p) { return _mm512_loadu_si512(p); }
    static void store(T* p, R v) { _mm512_storeu_si512(p, v); }
    static R low(R a, R b) {
      if constexpr (kBytes) return _mm512_min_epu8(a, b);
      else return _mm512_min_epu16(a, b);
    }
    static R high(R a, R b) {
      if constexpr (kBytes) return _mm512_max_epu8(a, b);
      else return _mm512_max_epu16(a, b);
    }
    static R mean(R a, R b) {
      if constexpr (kBytes) return _mm512_avg_epu8(a, b);
      else return _mm512_avg_epu16(a, b);
    }
  };
};

}  // namespace

extern const Kernels kKernelsAvx512;
constexpr Kernels kTable = makeKernels<Avx512>("AVX-512");
const Kernels kKernelsAvx512 = kTable;
}  // namespace deblends
