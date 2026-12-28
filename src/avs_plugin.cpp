// SPDX-License-Identifier: MIT
// AviSynth+ interface (3.7.5 or newer): DeblendS.
//
// A frame can only be requested while another one is calculated, so the statistics that are missing for a decision are
// measured one after the other under a mutex. Every source frame is read once for that, the last small pictures are kept.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "avisynth.h"
#include "core/cadence.hpp"
#include "core/decision.hpp"
#include "core/detection.hpp"
#include "core/kernels.hpp"
#include "core/overlay.hpp"
#include "core/picture.hpp"
#include "setup.hpp"
#include "statsfile.hpp"
#include "version.hpp"

using namespace deblends;

namespace {

const int kPlanes[3] = {PLANAR_Y, PLANAR_U, PLANAR_V};

PlaneIn readPlane(const PVideoFrame& f, int p) { return {f->GetReadPtr(kPlanes[p]), f->GetPitch(kPlanes[p])}; }
PlaneOut writePlane(PVideoFrame& f, int p) { return {f->GetWritePtr(kPlanes[p]), f->GetPitch(kPlanes[p])}; }

bool isYuv(const VideoInfo& vi) {
  const int bits = vi.BitsPerComponent();
  return vi.HasVideo() && vi.IsPlanar() && (vi.IsYUV() || vi.IsY()) && !vi.IsYUVA() && ((bits >= 8 && bits <= 16) || bits == 32);
}

int planesOf(const VideoInfo& vi) { return vi.IsY() ? 1 : 3; }
int subW(const VideoInfo& vi) { return vi.IsY() ? 0 : vi.GetPlaneWidthSubsampling(PLANAR_U); }
int subH(const VideoInfo& vi) { return vi.IsY() ? 0 : vi.GetPlaneHeightSubsampling(PLANAR_U); }

// The number VapourSynth gives this format, so that both hosts can use the same statistics file.
int32_t formatKey(const VideoInfo& vi) {
  const int32_t family = vi.IsY() ? 1 : 3;  // Gray, YUV
  const int bits = vi.BitsPerComponent();
  return family << 28 | (bits == 32 ? 1 : 0) << 24 | bits << 16 | subW(vi) << 8 | subH(vi);
}

bool fullRange(const PVideoFrame& f, IScriptEnvironment* env) {
  const AVSMap* props = env->getFramePropsRO(f);
  int error = 0;
  int64_t v = env->propGetInt(props, "_Range", 0, &error);
  if (!error) return v == 1;
  v = env->propGetInt(props, "_ColorRange", 0, &error);
  return !error && v == 0;
}

// Statistics of a clip, frame by frame.
class Meter {
 public:
  Meter(PClip clip, const DetectionSettings& settings, const Kernels& kernels)
      : clip_(clip), planes_(planesOf(clip->GetVideoInfo())), detection_(settings), kernels_(kernels) {}

  FrameStats measure(int n, IScriptEnvironment* env) {
    int first = 0, last = 0;
    detection_.window(n, first, last);
    const uint8_t* pictures[Detection::kWindow] = {};
    small_.erase(small_.begin(), small_.lower_bound(first));
    small_.erase(small_.upper_bound(last), small_.end());
    for (int k = first; k <= last; ++k) {
      auto found = small_.find(k);
      if (found == small_.end()) {
        std::vector<uint8_t> picture(static_cast<size_t>(detection_.width()) * static_cast<size_t>(detection_.height()));
        const PVideoFrame f = clip_->GetFrame(k, env);
        PlaneIn planes[3] = {};
        for (int p = 0; p < planes_; ++p) planes[p] = readPlane(f, p);
        detection_.shrink(planes, fullRange(f, env), picture.data(), kernels_);
        found = small_.emplace(k, std::move(picture)).first;
      }
      pictures[k - first] = found->second.data();
    }
    return detection_.measure(n, pictures);
  }

  void forget() { small_.clear(); }

 private:
  PClip clip_;
  int planes_;
  Detection detection_;
  const Kernels& kernels_;
  std::map<int, std::vector<uint8_t>> small_;
};

struct Setup {
  Settings settings;
  int variant = -1;
  DetectionSettings detection;
  Decimation decimation;
  const Kernels* kernels = nullptr;
  std::string shownMode;  // omode for the text in the picture, empty = no text
  std::string statsPath;
  StatsKey statsKey;
};

class DeblendS : public GenericVideoFilter {
 public:
  DeblendS(PClip clip, PClip dclip, PClip interp, const Setup& setup, IScriptEnvironment* env)
      : GenericVideoFilter(clip),
        interp_(interp),
        setup_(setup),
        frames_(vi.num_frames),
        picture_{vi.width, vi.height, vi.BitsPerComponent(), subW(vi), subH(vi), planesOf(vi)},
        meter_(dclip, setup.detection, *setup.kernels),
        timeline_(setup.settings, vi.num_frames) {
    if (!setup_.statsPath.empty()) {
      std::vector<FrameStats> saved;
      if (readStats(setup_.statsPath, setup_.statsKey, saved) && fits(saved, env)) {
        for (int k = 0; k < frames_; ++k) timeline_.store(k, saved[static_cast<size_t>(k)]);
        setup_.statsPath.clear();
      }
      meter_.forget();
      if (!setup_.statsPath.empty() && !canWriteStats(setup_.statsPath)) env->ThrowError("DeblendS: %s%s", kStatsError, setup_.statsPath.c_str());
    }
    const Decimation& d = setup_.decimation;
    if (setup_.settings.cadence.decimates()) {
      int64_t num = d.fpsNum, den = d.fpsDen;
      while (num > std::numeric_limits<unsigned>::max() || den > std::numeric_limits<unsigned>::max()) {
        num /= 2;
        den /= 2;
      }
      vi.num_frames = d.frames;
      vi.SetFPS(static_cast<unsigned>(num), static_cast<unsigned>(den));
    }
  }

  PVideoFrame __stdcall GetFrame(int n, IScriptEnvironment* env) override {
    n = std::min(std::max(n, 0), vi.num_frames - 1);
    const int source = setup_.decimation.source(n);
    FrameStats measured;
    const Choice c = choose(source, n == vi.num_frames - 1, measured, env);
    PVideoFrame out = render(c, env);
    const double thresh = std::fabs(setup_.settings.thresh) + 0.01;
    const bool motion = setup_.detection.motion;
    if (!setup_.shownMode.empty()) {
      env->MakeWritable(&out);
      PlaneOut planes[3] = {};
      for (int p = 0; p < picture_.planes; ++p) planes[p] = writePlane(out, p);
      drawText(planes, picture_, describe(source, setup_.shownMode, c, thresh, measured, motion));
    }
    AVSMap* props = env->getFramePropsRW(out);
    env->propSetInt(props, "DeblendTarget", c.target, PROPAPPENDMODE_REPLACE);
    env->propSetInt(props, "DeblendUseMec", c.merge, PROPAPPENDMODE_REPLACE);
    env->propSetInt(props, "DeblendIsBlend", c.blend, PROPAPPENDMODE_REPLACE);
    env->propSetInt(props, "DeblendUsePP", c.rebuild, PROPAPPENDMODE_REPLACE);
    env->propSetFloat(props, "DeblendThr", thresh, PROPAPPENDMODE_REPLACE);
    env->propSetInt(props, "DeblendBlendMin", measured.blendMin, PROPAPPENDMODE_REPLACE);
    env->propSetInt(props, "DeblendBlendMax", measured.blendMax, PROPAPPENDMODE_REPLACE);
    env->propSetInt(props, "DeblendDiffMax", measured.diffMax, PROPAPPENDMODE_REPLACE);
    if (motion) env->propSetFloat(props, "DeblendMotion", measured.motion, PROPAPPENDMODE_REPLACE);
    if (vi.num_frames != frames_) {
      env->propSetInt(props, "_DurationNum", vi.fps_denominator, PROPAPPENDMODE_REPLACE);
      env->propSetInt(props, "_DurationDen", vi.fps_numerator, PROPAPPENDMODE_REPLACE);
    }
    return out;
  }

  int __stdcall SetCacheHints(int hints, int) override { return hints == CACHE_GET_MTMODE ? MT_NICE_FILTER : 0; }

 private:
  int inside(int n) const { return std::max(0, std::min(n, frames_ - 1)); }

  bool fits(const std::vector<FrameStats>& saved, IScriptEnvironment* env) {
    for (int i = 0; i < kProbes; ++i) {
      const int n = probeFrame(i, frames_);
      meter_.forget();
      if (!sameStats(meter_.measure(n, env), saved[static_cast<size_t>(n)], setup_.detection.motion)) return false;
    }
    return true;
  }

  // last: the last frame of the output, which may come before the end of the input that the statistics file needs
  Choice choose(int n, bool last, FrameStats& stats, IScriptEnvironment* env) {
    Choice c;
    const std::lock_guard<std::mutex> lock(mutex_);
    int first = 0, end = 0;
    const auto measure = [&]() {
      for (int k = first; k <= end; ++k) {
        if (!timeline_.has(k)) timeline_.store(k, meter_.measure(k, env));
      }
    };
    while (!timeline_.resolve(n, c, first, end)) measure();
    stats = timeline_.stats()[static_cast<size_t>(n)];
    if (setup_.statsPath.empty()) return c;
    if (last && timeline_.missing() <= kFinish) {
      first = 0;
      end = frames_ - 1;
      measure();
    }
    if (timeline_.missing() == 0) {
      const std::string path = setup_.statsPath;
      setup_.statsPath.clear();
      // the frames are fine without the file, and the host has no log
      if (!writeStats(path, setup_.statsKey, timeline_.stats())) std::fprintf(stderr, "DeblendS: %s%s\n", kStatsError, path.c_str());
    }
    return c;
  }

  PVideoFrame render(const Choice& c, IScriptEnvironment* env) {
    const bool replaced = !c.rebuild && c.blend && interp_;
    if (replaced || (!c.rebuild && !c.merge)) {
      PVideoFrame f = replaced ? interp_->GetFrame(std::min(c.target, interp_->GetVideoInfo().num_frames - 1), env)
                               : child->GetFrame(c.target, env);
      env->MakePropertyWritable(&f);
      return f;
    }
    const int offset = c.rebuild ? -1 : 0, count = c.rebuild ? 4 : 2;
    PVideoFrame in[4];
    for (int i = 0; i < count; ++i) in[i] = child->GetFrame(inside(c.target + offset + i), env);
    PVideoFrame out = env->NewVideoFrameP(vi, &in[-offset]);
    if (c.rebuild) {
      PlaneIn planes[4][3] = {};
      PlaneOut target[3] = {};
      for (int p = 0; p < picture_.planes; ++p) {
        for (int i = 0; i < 4; ++i) planes[i][p] = readPlane(in[i], p);
        target[p] = writePlane(out, p);
      }
      rebuild(setup_.variant, picture_, planes[0], planes[1], planes[2], planes[3], target, *setup_.kernels);
    } else {
      for (int p = 0; p < picture_.planes; ++p) {
        merge(readPlane(in[0], p), readPlane(in[1], p), writePlane(out, p), out->GetRowSize(kPlanes[p]) / vi.ComponentSize(),
              out->GetHeight(kPlanes[p]), vi.BitsPerComponent(), *setup_.kernels);
      }
    }
    return out;
  }

  PClip interp_;
  Setup setup_;
  int frames_;  // of the input
  Picture picture_;
  std::mutex mutex_;  // guards everything below
  Meter meter_;
  Timeline timeline_;
};

// ---------------------------------------------------------------------------------------------------------------------

void need(bool condition, const char* message, IScriptEnvironment* env) {
  if (!condition) env->ThrowError("DeblendS: %s", message);
}

enum Arg { kClip, kDclip, kInterp, kOmode, kMode, kThresh, kBsize, kFpsnum, kFpsden, kDenoise, kStatsfile, kShow, kOpt };

AVSValue __cdecl create(AVSValue args, void*, IScriptEnvironment* env) {
  try {
    env->CheckVersion(10);
  } catch (const AvisynthError&) {
    env->ThrowError("DeblendS: needs AviSynth+ 3.7.5 or newer");
  }
  const PClip clip = args[kClip].AsClip();
  const PClip dclip = args[kDclip].Defined() ? args[kDclip].AsClip() : clip;
  const PClip interp = args[kInterp].Defined() ? args[kInterp].AsClip() : PClip();
  const VideoInfo& vi = clip->GetVideoInfo();
  const VideoInfo& dvi = dclip->GetVideoInfo();
  need(isYuv(vi), "clip must be planar YUV or Y with 8 to 16 bit or 32 bit float", env);
  need(!vi.IsFieldBased() && !dvi.IsFieldBased(), "separated fields are not supported", env);
  need(vi.num_frames >= kMinFrames, "clip must have at least 5 frames", env);
  need(isYuv(dvi), "dclip must be planar YUV or Y with 8 to 16 bit or 32 bit float", env);
  need(dvi.num_frames == vi.num_frames, kDclipLengthError, env);
  if (interp) {
    const VideoInfo& ivi = interp->GetVideoInfo();
    need(ivi.IsSameColorspace(vi) && ivi.width == vi.width && ivi.height == vi.height, kInterpError, env);
  }

  Setup setup;
  Settings& s = setup.settings;
  need(parseOmode(args[kOmode].AsString("6"), s, setup.variant), kOmodeError, env);
  need(!s.pp || vi.BitsPerComponent() <= 16, kFloatError, env);
  s.mode = args[kMode].AsInt(2);
  need(s.mode >= -4 && s.mode <= 4, kModeError, env);
  s.thresh = args[kThresh].AsFloat(16.0F);
  const int bsize = args[kBsize].AsInt(32);
  need(bsize >= 8 && bsize <= 256, kBsizeError, env);
  setup.kernels = selectKernels(args[kOpt].AsInt(-1));
  need(setup.kernels != nullptr, kOptError, env);

  const bool resolve = !s.pp && s.omode == 6;
  const int num = args[kFpsnum].AsInt(0), den = args[kFpsden].AsInt(1);
  need(num >= 0 && den > 0, kRateError, env);
  need(!resolve || (vi.fps_numerator && vi.fps_denominator), kNoRateError, env);
  const double sourceRate = vi.fps_numerator && vi.fps_denominator ? static_cast<double>(vi.fps_numerator) / vi.fps_denominator : 25.0;
  const double targetRate = num > 0 ? static_cast<double>(num) / den : nearestLowerRate(sourceRate);
  s.cadence = cadence(sourceRate, targetRate, resolve);
  setup.decimation = decimation(s.cadence, vi.fps_numerator, vi.fps_denominator, vi.num_frames);
  need(setup.decimation.frames > 0, "clip is too short for this frame rate", env);

  setup.statsPath = args[kStatsfile].AsString("");
  DetectionSettings& d = setup.detection;
  d.width = dvi.width;
  d.height = dvi.height;
  d.bits = dvi.BitsPerComponent();
  d.subW = subW(dvi);
  d.subH = subH(dvi);
  d.frames = dvi.num_frames;
  d.bsize = bsize;
  d.chroma = s.mode < 0 && !dvi.IsY();  // Y has none
  d.pp = s.pp;
  d.motion = !s.pp && (s.omode == 6 || !setup.statsPath.empty());
  d.denoise = args[kDenoise].AsBool(false);
  setup.statsKey = {vi.num_frames, dvi.width, dvi.height, formatKey(dvi), bsize, d.chroma, d.pp, d.denoise};

  if (args[kShow].AsBool(false)) setup.shownMode = args[kOmode].AsString("6");

  try {
    return new DeblendS(clip, dclip, interp, setup, env);
  } catch (const std::exception& e) {
    env->ThrowError("DeblendS: %s", e.what());
  }
  return AVSValue();
}

}  // namespace

const AVS_Linkage* AVS_linkage = nullptr;

#if defined(_WIN32)
#define DEBLENDS_AVS_EXPORT extern "C" __declspec(dllexport)
#else
#define DEBLENDS_AVS_EXPORT extern "C" __attribute__((visibility("default")))
#endif

DEBLENDS_AVS_EXPORT const char* __stdcall AvisynthPluginInit3(IScriptEnvironment* env, const AVS_Linkage* const vectors) {
  AVS_linkage = vectors;
  env->AddFunction("DeblendS",
                   "c[dclip]c[interp]c[omode]s[mode]i[thresh]f[bsize]i[fpsnum]i[fpsden]i[denoise]b[statsfile]s[show]b[opt]i", create, nullptr);
  return "DeblendS " DEBLENDS_VERSION " - removes blended frames";
}
