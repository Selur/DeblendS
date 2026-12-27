// SPDX-License-Identifier: MIT
#include "core/ops_sse.hpp"

namespace deblends {
extern const Kernels kKernelsSse2;
constexpr Kernels kTable = makeKernels<Sse>("SSE2");
const Kernels kKernelsSse2 = kTable;
}  // namespace deblends
