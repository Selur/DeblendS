// SPDX-License-Identifier: MIT
// Pixel operations: statistics of the small detection pictures, merging, rebuilding of blends, detection denoise.
// Integer results equal the VapourSynth core filters (and akarin.Expr) the script deblendS.py is built from.
#pragma once

#include <cstddef>
#include <cstdint>

#include "core/kernels.hpp"

namespace deblends {

struct PlaneIn {
  const void* data;
  ptrdiff_t stride;  // bytes
};
struct PlaneOut {
  void* data;
  ptrdiff_t stride;
};

struct Range {
  int min;
  int max;
};
// Smallest and largest sample of an 8 bit plane.
Range minMax(PlaneIn p, int width, int height);
// Motion metric: mean absolute difference of two 8 bit planes, in the scale FrameStats::motion expects.
double motionMetric(PlaneIn a, PlaneIn b, int width, int height);

// Mean of two planes; bits = 8..16, or 32 for float samples.
void merge(PlaneIn a, PlaneIn b, PlaneOut out, int width, int height, int bits, const Kernels& k);

struct Picture {
  int width;  // luma
  int height;
  int bits;  // 8..16
  int subW;  // log2 of the chroma subsampling, 0..2
  int subH;
  int planes = 3;  // 1 = Gray
};
// Rebuilds a blended frame from itself and its neighbours; variant 0..3 = pp0..pp3. Integer only.
void rebuild(int variant, const Picture& format, const PlaneIn (&previous)[3], const PlaneIn (&current)[3],
             const PlaneIn (&next)[3], const PlaneIn (&next2)[3], const PlaneOut (&out)[3], const Kernels& k);

// RemoveGrain mode 2, then mode 12, borders mirrored; bits = 8..16, or 32 for float samples.
void removeGrain(PlaneIn in, PlaneOut out, int width, int height, int bits, const Kernels& k);

}  // namespace deblends
