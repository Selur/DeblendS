// SPDX-License-Identifier: MIT
#include "core/kernels_impl.hpp"

namespace deblends {
extern const Kernels kKernelsC;
constexpr Kernels kTable = makeKernels<Scalar>("C++");
const Kernels kKernelsC = kTable;
}  // namespace deblends
