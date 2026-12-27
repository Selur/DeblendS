// SPDX-License-Identifier: MIT
// Row loops of the pixel operations, one table per instruction set, all with the same results.
#pragma once

#include <cstdint>

namespace deblends {

// T: uint8_t or uint16_t. Rows never overlap, except where a parameter is read and written.
template <typename T>
struct RowKernels {
  // 3x3 mean of the 8 neighbours / the 1 2 1 filter of row b, edges repeated, ties to even. columns: width + 2 entries.
  void (*box)(const T* a, const T* b, const T* c, T* o, int32_t* columns, int width);
  void (*gauss)(const T* a, const T* b, const T* c, T* o, int32_t* columns, int width);
  // 3x3 maximum, edges repeated. columns: width + 2 entries.
  void (*maximum)(const T* a, const T* b, const T* c, T* o, T* columns, int width);
  // 2 * a - b
  void (*extrapolate)(const T* a, const T* b, T* o, int32_t peak, int width);
  // a - b + half
  void (*difference)(const T* a, const T* b, T* o, int32_t half, int32_t peak, int width);
  // squared difference between smooth and p, itself limited to the range around half
  void (*squares)(const T* smooth, const T* p, float* o, int32_t half, int32_t peak, int width);
  // a / (a + b) * peak
  void (*share)(const float* a, const float* b, T* o, int32_t peak, int width);
  // mask from the differences before (a) and after (b) a frame
  void (*differenceMask)(const T* a, const T* b, T* o, int bits, int width);
  // o keeps its value unless it is between 0 and peak and d is 0 or peak
  void (*decide)(const T* d, T* o, int32_t peak, int width);
  // a where the mask is 0, b where it is peak
  void (*masked)(const T* a, const T* b, const T* mask, T* o, int bits, int width);
  // b + c - (a + d) / 2, ties to even
  void (*around)(const T* a, const T* b, const T* c, const T* d, T* o, int32_t peak, int width);
  // (a + b + 1) / 2
  void (*merge)(const T* a, const T* b, T* o, int width);
  // b limited to the second smallest and second largest neighbour; rows readable from -1 to width
  void (*clip)(const T* a, const T* b, const T* c, T* o, int width);
  // 1 2 1 filter rounded up; rows readable from -1 to width
  void (*blur)(const T* a, const T* b, const T* c, T* o, int width);
  // sum += weight * (p << extra), both factors below 65536
  void (*weigh)(const T* p, int32_t* sum, int32_t weight, int extra, int width);
};

struct Kernels {
  const char* name;
  RowKernels<uint8_t> u8;
  RowKernels<uint16_t> u16;
};

// opt: -1 = best of this processor, 0 = plain C++, 1 = SSE2 or NEON, 2 = SSE4.1, 3 = AVX, 4 = AVX2,
// 5 = AVX-512.
// Null when the processor or the build does not have it.
const Kernels* selectKernels(int opt);

}  // namespace deblends
