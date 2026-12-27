// SPDX-License-Identifier: MIT
#define DEBLENDS_SSE41
#include "core/ops_sse.hpp"

namespace deblends {
extern const Kernels kKernelsAvx;
constexpr Kernels kTable = makeKernels<Sse>("AVX");
const Kernels kKernelsAvx = kTable;
}  // namespace deblends
