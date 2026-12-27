// SPDX-License-Identifier: MIT
#define DEBLENDS_SSE41
#include "core/ops_sse.hpp"

namespace deblends {
extern const Kernels kKernelsSse41;
constexpr Kernels kTable = makeKernels<Sse>("SSE4.1");
const Kernels kKernelsSse41 = kTable;
}  // namespace deblends
