// SPDX-License-Identifier: MIT
#include "core/kernels.hpp"

#if defined(DEBLENDS_X86) && defined(_MSC_VER)
#include <immintrin.h>
#include <intrin.h>
#endif

namespace deblends {

extern const Kernels kKernelsC;

#if defined(DEBLENDS_X86)
extern const Kernels kKernelsSse2;
extern const Kernels kKernelsSse41;
extern const Kernels kKernelsAvx;
extern const Kernels kKernelsAvx2;
extern const Kernels kKernelsAvx512;

namespace {

// Highest usable level: 1 SSE2, 2 SSE4.1, 3 AVX, 4 AVX2, 5 AVX-512.
int detect() {
#if defined(_MSC_VER)
  int r[4];
  __cpuid(r, 0);
  const int leaves = r[0];
  __cpuid(r, 1);
  const bool sse41 = (r[2] >> 19) & 1;
  const bool saved = ((r[2] >> 27) & 1) && (_xgetbv(0) & 6) == 6;  // the system keeps the upper halves
  const bool avx = ((r[2] >> 28) & 1) && saved;
  const bool wide = avx && (_xgetbv(0) & 0xE0) == 0xE0;
  bool avx2 = false, avx512 = false;
  if (leaves >= 7) {
    __cpuidex(r, 7, 0);
    avx2 = avx && ((r[1] >> 5) & 1);
    avx512 = avx2 && wide && ((r[1] >> 16) & 1) && ((r[1] >> 17) & 1) && ((r[1] >> 30) & 1);  // F, DQ, BW
  }
#else
  __builtin_cpu_init();
  const bool sse41 = __builtin_cpu_supports("sse4.1");
  const bool avx = __builtin_cpu_supports("avx");
  const bool avx2 = __builtin_cpu_supports("avx2");
  const bool avx512 =
      avx2 && __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512dq") && __builtin_cpu_supports("avx512bw");
#endif
  return avx512 ? 5 : avx2 ? 4 : avx ? 3 : sse41 ? 2 : 1;
}

}  // namespace

const Kernels* selectKernels(int opt) {
  static const int best = detect();
  if (opt < -1 || opt > best) return nullptr;
  switch (opt < 0 ? best : opt) {
    case 0: return &kKernelsC;
    case 1: return &kKernelsSse2;
    case 2: return &kKernelsSse41;
    case 3: return &kKernelsAvx;
    case 4: return &kKernelsAvx2;
    default: return &kKernelsAvx512;
  }
}

#elif defined(DEBLENDS_NEON)
extern const Kernels kKernelsNeon;

const Kernels* selectKernels(int opt) {
  if (opt < -1 || opt > 1) return nullptr;
  return opt == 0 ? &kKernelsC : &kKernelsNeon;
}

#else
const Kernels* selectKernels(int opt) { return opt == -1 || opt == 0 ? &kKernelsC : nullptr; }
#endif

}  // namespace deblends
