// SPDX-License-Identifier: MIT
// C interface to the core for test_core.py; not part of the plugin.
#include "core/cadence.hpp"
#include "core/decision.hpp"
#include "core/kernels.hpp"
#include "core/picture.hpp"

#if defined(_WIN32)
#define API extern "C" __declspec(dllexport)
#else
#define API extern "C" __attribute__((visibility("default")))
#endif

using namespace deblends;

namespace {
const Kernels* kernels = selectKernels(-1);
}

// Name of the instruction set that is used from now on, null when it is not available.
API const char* t_kernels(int opt) {
  const Kernels* k = selectKernels(opt);
  if (!k) return nullptr;
  kernels = k;
  return k->name;
}

// out: numr, denm, output frames, fpsNum, fpsDen; sources: input frame of every output frame (at least `frames` entries)
API void t_cadence(int64_t fpsNum, int64_t fpsDen, double target, int resolve, int frames, int64_t* out, int32_t* sources, double* frfac) {
  const double source = static_cast<double>(fpsNum) / static_cast<double>(fpsDen);
  const Cadence c = cadence(source, target > 0 ? target : nearestLowerRate(source), resolve != 0);
  const Decimation d = decimation(c, fpsNum, fpsDen, frames);
  out[0] = c.numr;
  out[1] = c.denm;
  out[2] = d.frames;
  out[3] = d.fpsNum;
  out[4] = d.fpsDen;
  *frfac = c.frfac;
  for (int n = 0; n < d.frames && n < frames; ++n) sources[n] = d.source(n);
}

// stats: frames x (blend min, blend max, diff max, motion); out: frames x (target, merge, blend, rebuild).
// Returns how many frames could be resolved.
API int t_decide(const double* stats, int frames, int64_t fpsNum, int64_t fpsDen, double target, int omode, int pp, int mode,
                 double thresh, int32_t* out) {
  Settings s;
  s.cadence = cadence(static_cast<double>(fpsNum) / static_cast<double>(fpsDen), target, !pp && omode == 6);
  s.thresh = thresh;
  s.mode = mode;
  s.omode = omode;
  s.pp = pp != 0;
  Timeline line(s, frames);
  for (int n = 0; n < frames; ++n, stats += 4) {
    line.push({static_cast<int>(stats[0]), static_cast<int>(stats[1]), static_cast<int>(stats[2]), stats[3]});
  }
  int resolved = 0;
  for (int n = 0; n < frames; ++n, out += 4) {
    Choice c;
    resolved += line.resolve(n, c);
    out[0] = c.target;
    out[1] = c.merge;
    out[2] = c.blend;
    out[3] = c.rebuild;
  }
  return resolved;
}

API void t_minmax(const void* a, ptrdiff_t stride, int width, int height, int32_t* out) {
  const Range r = minMax({a, stride}, width, height);
  out[0] = r.min;
  out[1] = r.max;
}
API double t_motion(const void* a, const void* b, ptrdiff_t stride, int width, int height) {
  return motionMetric({a, stride}, {b, stride}, width, height);
}
API void t_merge(const void* a, const void* b, void* out, ptrdiff_t stride, int width, int height, int bits) {
  merge({a, stride}, {b, stride}, {out, stride}, width, height, bits, *kernels);
}
API void t_denoise(const void* a, void* out, ptrdiff_t stride, int width, int height, int bits) {
  removeGrain({a, stride}, {out, stride}, width, height, bits, *kernels);
}
// in: 12 planes (previous, current, next, next2 with 3 planes each) without padding, out: 3 planes
API void t_rebuild(int variant, int width, int height, int bits, int subW, int subH, const void* const* in, void* const* out) {
  const int bytes = bits > 8 ? 2 : 1;
  PlaneIn planes[4][3];
  PlaneOut result[3];
  for (int p = 0; p < 3; ++p) {
    const ptrdiff_t stride = static_cast<ptrdiff_t>(p ? width >> subW : width) * bytes;
    for (int f = 0; f < 4; ++f) planes[f][p] = {in[f * 3 + p], stride};
    result[p] = {out[p], stride};
  }
  rebuild(variant, {width, height, bits, subW, subH}, planes[0], planes[1], planes[2], planes[3], result, *kernels);
}
