// SPDX-License-Identifier: MIT
// C interface to the core for test_core.py; not part of the plugin.
#include <vector>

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
API int t_decide(const double* stats, int frames, int64_t fpsNum, int64_t fpsDen, double target, int omode, int pp, int mode,
                 double thresh, int32_t* out) {
  Settings s;
  s.cadence = cadence(static_cast<double>(fpsNum) / static_cast<double>(fpsDen), target, !pp && omode == 6);
  s.thresh = thresh;
  s.mode = mode;
  s.omode = omode;
  s.pp = pp != 0;
  Decider decider(s);
  std::vector<Decision> all;
  for (int n = 0; n < frames; ++n, stats += 4) {
    all.push_back(decider.next({static_cast<int>(stats[0]), static_cast<int>(stats[1]), static_cast<int>(stats[2]), stats[3]}));
  }
  for (const Decision& d : all) {
    const int shown = d.target < 0 ? 0 : d.target < frames ? d.target : frames - 1;
    out[0] = shown;
    out[1] = d.merge;
    out[2] = all[static_cast<size_t>(shown)].blend;
    out[3] = d.rebuild;
    out += 4;
  }
  return frames;
}

// The same decisions for the frames in `order` through a Timeline that is given statistics only when it asks for them.
// needed: how many it had asked for after each frame. reach: largest |offs| / denm of the run from frame 0 on.
API void t_jump(const double* stats, int frames, int64_t fpsNum, int64_t fpsDen, double target, int omode, int pp, int mode, double thresh,
                const int32_t* order, int count, int32_t* out, int32_t* needed, double* reach) {
  Settings s;
  s.cadence = cadence(static_cast<double>(fpsNum) / static_cast<double>(fpsDen), target, !pp && omode == 6);
  s.thresh = thresh;
  s.mode = mode;
  s.omode = omode;
  s.pp = pp != 0;
  const auto at = [&](int n) {
    const double* p = stats + 4 * static_cast<ptrdiff_t>(n);
    return FrameStats{static_cast<int>(p[0]), static_cast<int>(p[1]), static_cast<int>(p[2]), p[3]};
  };
  *reach = 0;
  Decider decider(s);
  for (int n = 0; n < frames; ++n) {
    decider.next(at(n));
    const double r = decider.position().offs / static_cast<double>(s.cadence.denm);
    *reach = r > *reach ? r : -r > *reach ? -r : *reach;
  }
  Timeline line(s, frames);
  for (int i = 0; i < count; ++i, out += 4) {
    Choice c;
    int first = 0, last = 0;
    while (!line.resolve(order[i], c, first, last)) {
      for (int k = first; k <= last; ++k) line.store(k, at(k));
    }
    out[0] = c.target;
    out[1] = c.merge;
    out[2] = c.blend;
    out[3] = c.rebuild;
    needed[i] = frames - line.missing();
  }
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
