// SPDX-License-Identifier: MIT
// 128 bit operations; with DEBLENDS_SSE41 the instructions of SSE4.1. Also used for AVX, which has no wider integer operations.
#pragma once

#include <immintrin.h>

#include "core/kernels_impl.hpp"

namespace deblends {
namespace {

struct Sse {
  static constexpr int kLanes = 4;
  using I = __m128i;
  using F = __m128;
  static I set(int32_t v) { return _mm_set1_epi32(v); }
  static I load(const uint16_t* p) {
    return _mm_unpacklo_epi16(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(p)), _mm_setzero_si128());
  }
  static I load(const uint8_t* p) {
    const __m128i four = _mm_loadu_si32(p);
#if defined(DEBLENDS_SSE41)
    return _mm_cvtepu8_epi32(four);
#else
    const __m128i zero = _mm_setzero_si128();
    return _mm_unpacklo_epi16(_mm_unpacklo_epi8(four, zero), zero);
#endif
  }
  static I load(const int32_t* p) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)); }
  static I pack(I v) {
#if defined(DEBLENDS_SSE41)
    return _mm_packus_epi32(v, v);
#else
    v = _mm_srai_epi32(_mm_slli_epi32(v, 16), 16);
    return _mm_packs_epi32(v, v);
#endif
  }
  static void store(uint16_t* p, I v) { _mm_storel_epi64(reinterpret_cast<__m128i*>(p), pack(v)); }
  static void store(uint8_t* p, I v) {
    v = pack(v);
    _mm_storeu_si32(p, _mm_packus_epi16(v, v));
  }
  static void store(int32_t* p, I v) { _mm_storeu_si128(reinterpret_cast<__m128i*>(p), v); }
  static I add(I a, I b) { return _mm_add_epi32(a, b); }
  static I sub(I a, I b) { return _mm_sub_epi32(a, b); }
  static I mul(I a, I b) {
#if defined(DEBLENDS_SSE41)
    return _mm_mullo_epi32(a, b);
#else
    return _mm_or_si128(_mm_mullo_epi16(a, b), _mm_slli_epi32(_mm_mulhi_epu16(a, b), 16));
#endif
  }
  static I low(I a, I b) {
#if defined(DEBLENDS_SSE41)
    return _mm_min_epi32(a, b);
#else
    return pick(_mm_cmpgt_epi32(a, b), b, a);
#endif
  }
  static I high(I a, I b) {
#if defined(DEBLENDS_SSE41)
    return _mm_max_epi32(a, b);
#else
    return pick(_mm_cmpgt_epi32(a, b), a, b);
#endif
  }
  template <int N>
  static I left(I a) { return _mm_slli_epi32(a, N); }
  template <int N>
  static I right(I a) { return _mm_srai_epi32(a, N); }
  static I rightBits(I a, int n) { return _mm_srl_epi32(a, _mm_cvtsi32_si128(n)); }
  static I leftBits(I a, int n) { return _mm_sll_epi32(a, _mm_cvtsi32_si128(n)); }
  static I greater(I a, I b) { return _mm_cmpgt_epi32(a, b); }
  static I equal(I a, I b) { return _mm_cmpeq_epi32(a, b); }
  static I both(I a, I b) { return _mm_and_si128(a, b); }
  static I either(I a, I b) { return _mm_or_si128(a, b); }
  static I pick(I mask, I a, I b) { return _mm_or_si128(_mm_and_si128(mask, a), _mm_andnot_si128(mask, b)); }
  static F setF(float v) { return _mm_set1_ps(v); }
  static F loadF(const float* p) { return _mm_loadu_ps(p); }
  static void storeF(float* p, F v) { _mm_storeu_ps(p, v); }
  static F toF(I v) { return _mm_cvtepi32_ps(v); }
  static I nearest(F v) {
    const __m128 shift = _mm_set1_ps(8388608.0F);  // independent of the rounding mode of the thread for the conversion
    return _mm_cvttps_epi32(_mm_sub_ps(_mm_add_ps(v, shift), shift));
  }
  static F addF(F a, F b) { return _mm_add_ps(a, b); }
  static F mulF(F a, F b) { return _mm_mul_ps(a, b); }
  static F divF(F a, F b) { return _mm_div_ps(a, b); }
  static F lowF(F a, F b) { return _mm_min_ps(a, b); }
  static F highF(F a, F b) { return _mm_max_ps(a, b); }

  template <typename T>
  struct Native {
    static constexpr int kLanes = 16 / static_cast<int>(sizeof(T));
    static constexpr bool kBytes = sizeof(T) == 1;
    using R = __m128i;
    static R load(const T* p) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)); }
    static void store(T* p, R v) { _mm_storeu_si128(reinterpret_cast<__m128i*>(p), v); }
    static R low(R a, R b) {
      if constexpr (kBytes) return _mm_min_epu8(a, b);
#if defined(DEBLENDS_SSE41)
      else return _mm_min_epu16(a, b);
#else
      else return _mm_sub_epi16(a, _mm_subs_epu16(a, b));
#endif
    }
    static R high(R a, R b) {
      if constexpr (kBytes) return _mm_max_epu8(a, b);
#if defined(DEBLENDS_SSE41)
      else return _mm_max_epu16(a, b);
#else
      else return _mm_add_epi16(b, _mm_subs_epu16(a, b));
#endif
    }
    static R mean(R a, R b) {
      if constexpr (kBytes) return _mm_avg_epu8(a, b);
      else return _mm_avg_epu16(a, b);
    }
  };
};

}  // namespace
}  // namespace deblends
