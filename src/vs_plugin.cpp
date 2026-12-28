// SPDX-License-Identifier: MIT
// VapourSynth interface (API 4): deblends.DeblendS.
//
// Internal nodes reduce every frame to a small picture and pack its statistics into a tiny frame, so the core calculates
// them for many frames in parallel and caches them. The output filter requests the statistics its decision needs, then
// only the pictures that are shown.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include "VSHelper4.h"
#include "VapourSynth4.h"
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


// Owned node reference.
class Node {
 public:
  Node() = default;
  Node(VSNode* node, const VSAPI* api) : node_(node), api_(api) {}
  Node(Node&& other) noexcept : node_(other.node_), api_(other.api_) { other.node_ = nullptr; }
  Node& operator=(Node&& other) noexcept {
    std::swap(node_, other.node_);
    std::swap(api_, other.api_);
    return *this;
  }
  Node(const Node&) = delete;
  Node& operator=(const Node&) = delete;
  ~Node() {
    if (node_) api_->freeNode(node_);
  }
  Node share() const { return {node_ ? api_->addNodeRef(node_) : nullptr, api_}; }
  VSNode* get() const { return node_; }
  explicit operator bool() const { return node_ != nullptr; }
  const VSVideoInfo& info() const { return *api_->getVideoInfo(node_); }

 private:
  VSNode* node_ = nullptr;
  const VSAPI* api_ = nullptr;
};

int bitsOf(const VSVideoFormat& f) { return f.bitsPerSample; }

PlaneIn readPlane(const VSFrame* f, int plane, const VSAPI* api) { return {api->getReadPtr(f, plane), api->getStride(f, plane)}; }
PlaneOut writePlane(VSFrame* f, int plane, const VSAPI* api) { return {api->getWritePtr(f, plane), api->getStride(f, plane)}; }

// ---------------------------------------------------------------------------------------------------------------------
// Detection: one node with the small pictures, one with the statistics

constexpr int kRangeFull = 1;

// VapourSynth's rule: _Range decides, then the older _ColorRange with reversed values, limited without either.
bool fullRange(const VSFrame* f, const VSAPI* api) {
  const VSMap* props = api->getFramePropertiesRO(f);
  int error = 0;
  int64_t v = api->mapGetInt(props, "_Range", 0, &error);
  if (!error) return v == kRangeFull;
  v = api->mapGetInt(props, "_ColorRange", 0, &error);
  return !error && v == 0;
}

struct Small {
  Node clip;
  std::shared_ptr<const Detection> detection;
  const Kernels* kernels = nullptr;
};

const VSFrame* VS_CC smallGetFrame(int n, int reason, void* data, void**, VSFrameContext* ctx, VSCore* core, const VSAPI* api) {
  const auto* d = static_cast<const Small*>(data);
  if (reason == arInitial) {
    api->requestFrameFilter(n, d->clip.get(), ctx);
    return nullptr;
  }
  if (reason != arAllFramesReady) return nullptr;
  const VSFrame* src = api->getFrameFilter(n, d->clip.get(), ctx);
  const Detection& det = *d->detection;
  VSVideoFormat gray;
  api->queryVideoFormat(&gray, cfGray, stInteger, 8, 0, 0, core);
  // one row, so that the picture has no padding
  VSFrame* out = api->newVideoFrame(&gray, det.width() * det.height(), 1, nullptr, core);
  PlaneIn planes[3] = {};
  for (int p = 0; p < api->getVideoFrameFormat(src)->numPlanes; ++p) planes[p] = readPlane(src, p, api);
  det.shrink(planes, fullRange(src, api), api->getWritePtr(out, 0), *d->kernels);
  api->freeFrame(src);
  return out;
}

void VS_CC smallFree(void* data, VSCore*, const VSAPI*) { delete static_cast<Small*>(data); }

struct Stats {
  Node small;
  std::shared_ptr<const Detection> detection;
};

const VSFrame* VS_CC statsGetFrame(int n, int reason, void* data, void**, VSFrameContext* ctx, VSCore* core, const VSAPI* api) {
  const auto* d = static_cast<const Stats*>(data);
  int first = 0, last = 0;
  d->detection->window(n, first, last);
  if (reason == arInitial) {
    for (int k = first; k <= last; ++k) api->requestFrameFilter(k, d->small.get(), ctx);
    return nullptr;
  }
  if (reason != arAllFramesReady) return nullptr;
  const VSFrame* frames[Detection::kWindow] = {};
  const uint8_t* pictures[Detection::kWindow] = {};
  for (int k = first; k <= last; ++k) {
    frames[k - first] = api->getFrameFilter(k, d->small.get(), ctx);
    pictures[k - first] = api->getReadPtr(frames[k - first], 0);
  }
  const FrameStats s = d->detection->measure(n, pictures);
  for (int k = first; k <= last; ++k) api->freeFrame(frames[k - first]);

  VSVideoFormat gray;
  api->queryVideoFormat(&gray, cfGray, stInteger, 8, 0, 0, core);
  VSFrame* out = api->newVideoFrame(&gray, static_cast<int>(sizeof(FrameStats)), 1, nullptr, core);
  std::memcpy(api->getWritePtr(out, 0), &s, sizeof(s));
  return out;
}

void VS_CC statsFree(void* data, VSCore*, const VSAPI*) { delete static_cast<Stats*>(data); }

FrameStats unpack(const VSFrame* frame, const VSAPI* api) {
  FrameStats s;
  std::memcpy(&s, api->getReadPtr(frame, 0), sizeof(s));
  return s;
}

template <typename Data>
Node rowNode(const char* name, int width, int frames, VSFilterGetFrame getFrame, VSFilterFree free, std::unique_ptr<Data> d, const Node& source,
             int pattern, VSCore* core, const VSAPI* api) {
  VSVideoInfo vi{};
  api->queryVideoFormat(&vi.format, cfGray, stInteger, 8, 0, 0, core);
  vi.width = width;
  vi.height = 1;
  vi.numFrames = frames;
  const VSFilterDependency deps[] = {{source.get(), pattern}};
  VSNode* node = api->createVideoFilter2(name, &vi, getFrame, free, fmParallel, deps, 1, d.get(), core);
  if (!node) throw std::runtime_error(std::string("cannot create ") + name);
  d.release();
  return {node, api};
}

// Statistics of the frames of dclip, one frame of sizeof(FrameStats) bytes per frame of the clip.
Node statistics(const Node& dclip, int frames, const DetectionSettings& settings, const Kernels& kernels, VSCore* core, const VSAPI* api) {
  const auto detection = std::make_shared<const Detection>(settings);
  auto small = std::make_unique<Small>();
  small->clip = dclip.share();
  small->detection = detection;
  small->kernels = &kernels;
  const Node pictures = rowNode("DeblendSSmall", detection->width() * detection->height(), settings.frames, smallGetFrame, smallFree,
                                std::move(small), dclip, rpStrictSpatial, core, api);
  auto stats = std::make_unique<Stats>();
  stats->small = pictures.share();
  stats->detection = detection;
  return rowNode("DeblendSStats", static_cast<int>(sizeof(FrameStats)), frames, statsGetFrame, statsFree, std::move(stats), pictures, rpGeneral, core, api);
}

// ---------------------------------------------------------------------------------------------------------------------
// Output

struct Deblend {
  Node clip;
  Node interp;
  Node stats;
  VSVideoInfo vi{};
  Picture picture{};
  int variant = -1;  // pp0..pp3
  int frames = 0;    // of the input
  bool motion = false;  // the motion metric is measured
  double thresh = 0;
  Decimation decimation;
  const Kernels* kernels = nullptr;
  std::string shownMode;  // omode for the text in the picture, empty = no text

  std::string statsPath;  // empty = no file, or already written
  StatsKey statsKey;

  mutable std::mutex mutex;  // guards everything below
  std::unique_ptr<Timeline> timeline;
};

// What a frame request is waiting for, kept in frameData.
enum Phase : intptr_t { kCollect = 0, kPicture = 1 };

// Stores the choice in frameData.
void keep(void** frameData, const Choice& c) {
  frameData[0] = reinterpret_cast<void*>(static_cast<intptr_t>(kPicture));
  frameData[1] = reinterpret_cast<void*>(static_cast<intptr_t>(c.target));
  frameData[2] = reinterpret_cast<void*>(static_cast<intptr_t>((c.merge ? 1 : 0) | (c.blend ? 2 : 0) | (c.rebuild ? 4 : 0)));
}
Choice kept(void** frameData) {
  const auto flags = reinterpret_cast<intptr_t>(frameData[2]);
  return {static_cast<int>(reinterpret_cast<intptr_t>(frameData[1])), (flags & 1) != 0, (flags & 2) != 0, (flags & 4) != 0};
}

int clamped(int n, const Node& node) { return std::min(n, node.info().numFrames - 1); }
int inside(int n, const Deblend* d) { return std::max(0, std::min(n, d->frames - 1)); }

void requestPictures(const Choice& c, const Deblend* d, VSFrameContext* ctx, const VSAPI* api) {
  if (c.rebuild) {
    for (int i = -1; i <= 2; ++i) api->requestFrameFilter(inside(c.target + i, d), d->clip.get(), ctx);
  } else if (c.blend && d->interp) {
    api->requestFrameFilter(clamped(c.target, d->interp), d->interp.get(), ctx);
  } else {
    api->requestFrameFilter(c.target, d->clip.get(), ctx);
    if (c.merge) api->requestFrameFilter(inside(c.target + 1, d), d->clip.get(), ctx);
  }
}

// Requests either the pictures for source frame n or the next statistics that are missing for its decision. finish: for the
// last frame of the output, also the few statistics after it that only the statistics file needs.
void advance(int n, bool finish, Deblend* d, void** frameData, VSFrameContext* ctx, const VSAPI* api) {
  Choice choice;
  std::vector<int> wanted;
  {
    const std::lock_guard<std::mutex> lock(d->mutex);
    int first = 0, last = 0;
    bool ready = d->timeline->resolve(n, choice, first, last);
    if (ready && finish && !d->statsPath.empty() && d->timeline->missing() > 0 && d->timeline->missing() <= kFinish) {
      ready = false;
      first = 0;
      last = d->frames - 1;
    }
    if (!ready) {
      for (int k = first; k <= last; ++k) {
        if (!d->timeline->has(k)) wanted.push_back(k);
      }
    }
  }
  if (wanted.empty()) {
    keep(frameData, choice);
    requestPictures(choice, d, ctx, api);
    return;
  }
  // the ones that arrive are looked up again in this range
  frameData[0] = reinterpret_cast<void*>(static_cast<intptr_t>(kCollect));
  frameData[1] = new std::vector<int>(std::move(wanted));
  for (const int k : *static_cast<std::vector<int>*>(frameData[1])) api->requestFrameFilter(k, d->stats.get(), ctx);
}

// Hands the statistics that arrived to the decision logic.
void collect(Deblend* d, void** frameData, VSFrameContext* ctx, VSCore* core, const VSAPI* api) {
  const std::unique_ptr<std::vector<int>> wanted(static_cast<std::vector<int>*>(frameData[1]));
  frameData[1] = nullptr;
  std::string path;
  {
    const std::lock_guard<std::mutex> lock(d->mutex);
    for (const int k : *wanted) {
      const VSFrame* f = api->getFrameFilter(k, d->stats.get(), ctx);
      d->timeline->store(k, unpack(f, api));
      api->freeFrame(f);
    }
    if (d->timeline->missing() == 0) path.swap(d->statsPath);
  }
  // complete, so nothing changes the statistics any more
  if (!path.empty() && !writeStats(path, d->statsKey, d->timeline->stats())) {
    api->logMessage(mtWarning, ("DeblendS: " + (kStatsError + path)).c_str(), core);
  }
}

VSFrame* render(const Choice& c, const Deblend* d, VSFrameContext* ctx, VSCore* core, const VSAPI* api) {
  if (!c.rebuild && c.blend && d->interp) {
    const VSFrame* f = api->getFrameFilter(clamped(c.target, d->interp), d->interp.get(), ctx);
    VSFrame* out = api->copyFrame(f, core);
    api->freeFrame(f);
    return out;
  }
  if (!c.rebuild && !c.merge) {
    const VSFrame* f = api->getFrameFilter(c.target, d->clip.get(), ctx);
    VSFrame* out = api->copyFrame(f, core);
    api->freeFrame(f);
    return out;
  }

  const int offset = c.rebuild ? -1 : 0, count = c.rebuild ? 4 : 2;
  const VSFrame* in[4] = {};
  for (int i = 0; i < count; ++i) in[i] = api->getFrameFilter(inside(c.target + offset + i, d), d->clip.get(), ctx);
  const VSVideoFormat& f = d->vi.format;
  VSFrame* out = api->newVideoFrame(&f, d->vi.width, d->vi.height, in[-offset], core);
  if (c.rebuild) {
    PlaneIn planes[4][3] = {};
    PlaneOut target[3] = {};
    for (int p = 0; p < d->picture.planes; ++p) {
      for (int i = 0; i < 4; ++i) planes[i][p] = readPlane(in[i], p, api);
      target[p] = writePlane(out, p, api);
    }
    rebuild(d->variant, d->picture, planes[0], planes[1], planes[2], planes[3], target, *d->kernels);
  } else {
    for (int p = 0; p < d->picture.planes; ++p) {
      merge(readPlane(in[0], p, api), readPlane(in[1], p, api), writePlane(out, p, api), api->getFrameWidth(out, p),
            api->getFrameHeight(out, p), bitsOf(f), *d->kernels);
    }
  }
  for (int i = 0; i < count; ++i) api->freeFrame(in[i]);
  return out;
}

const VSFrame* VS_CC deblendGetFrame(int n, int reason, void* data, void** frameData, VSFrameContext* ctx, VSCore* core, const VSAPI* api) {
  auto* d = static_cast<Deblend*>(data);
  const int source = d->decimation.source(n);
  const bool finish = n == d->vi.numFrames - 1;
  if (reason == arInitial) {
    advance(source, finish, d, frameData, ctx, api);
    return nullptr;
  }
  if (reason == arError && reinterpret_cast<intptr_t>(frameData[0]) == kCollect) {
    delete static_cast<std::vector<int>*>(frameData[1]);
    frameData[1] = nullptr;
  }
  if (reason != arAllFramesReady) return nullptr;
  if (reinterpret_cast<intptr_t>(frameData[0]) == kCollect) {
    collect(d, frameData, ctx, core, api);
    advance(source, finish, d, frameData, ctx, api);
    return nullptr;
  }

  const Choice c = kept(frameData);
  FrameStats measured;
  {
    const std::lock_guard<std::mutex> lock(d->mutex);
    measured = d->timeline->stats()[static_cast<size_t>(source)];
  }
  VSFrame* out = render(c, d, ctx, core, api);
  if (!d->shownMode.empty()) {
    PlaneOut planes[3] = {};
    for (int p = 0; p < d->picture.planes; ++p) planes[p] = writePlane(out, p, api);
    drawText(planes, d->picture, describe(source, d->shownMode, c, d->thresh, measured, d->motion));
  }
  VSMap* props = api->getFramePropertiesRW(out);
  api->mapSetInt(props, "DeblendTarget", c.target, maReplace);
  api->mapSetInt(props, "DeblendUseMec", c.merge, maReplace);
  api->mapSetInt(props, "DeblendIsBlend", c.blend, maReplace);
  api->mapSetInt(props, "DeblendUsePP", c.rebuild, maReplace);
  api->mapSetFloat(props, "DeblendThr", d->thresh, maReplace);
  api->mapSetInt(props, "DeblendBlendMin", measured.blendMin, maReplace);
  api->mapSetInt(props, "DeblendBlendMax", measured.blendMax, maReplace);
  api->mapSetInt(props, "DeblendDiffMax", measured.diffMax, maReplace);
  if (d->motion) api->mapSetFloat(props, "DeblendMotion", measured.motion, maReplace);
  if (d->decimation.frames != d->frames) {
    api->mapSetInt(props, "_DurationNum", d->vi.fpsDen, maReplace);
    api->mapSetInt(props, "_DurationDen", d->vi.fpsNum, maReplace);
  }
  return out;
}

void VS_CC deblendFree(void* data, VSCore*, const VSAPI*) { delete static_cast<Deblend*>(data); }

// ---------------------------------------------------------------------------------------------------------------------

class In {
 public:
  In(const VSMap* map, const VSAPI* api) : map_(map), api_(api) {}
  int64_t number(const char* key, int64_t fallback) const {
    int error = 0;
    const int64_t v = api_->mapGetInt(map_, key, 0, &error);
    return error ? fallback : v;
  }
  double real(const char* key, double fallback) const {
    int error = 0;
    const double v = api_->mapGetFloat(map_, key, 0, &error);
    return error ? fallback : v;
  }
  std::string text(const char* key, const char* fallback) const {
    int error = 0;
    const char* v = api_->mapGetData(map_, key, 0, &error);
    return error ? fallback : std::string(v, static_cast<size_t>(api_->mapGetDataSize(map_, key, 0, nullptr)));
  }
  Node node(const char* key) const {
    int error = 0;
    VSNode* v = api_->mapGetNode(map_, key, 0, &error);
    return {error ? nullptr : v, api_};
  }

 private:
  const VSMap* map_;
  const VSAPI* api_;
};

void need(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

int64_t inRange(int64_t value, int64_t low, int64_t high, const char* message) {
  need(value >= low && value <= high, message);
  return value;
}

bool isYuv(const VSVideoInfo& vi) {
  const VSVideoFormat& f = vi.format;
  return vsh::isConstantVideoFormat(&vi) && (f.colorFamily == cfYUV || f.colorFamily == cfGray) &&
         (f.sampleType == stInteger ? f.bitsPerSample <= 16 : f.bitsPerSample == 32);
}

// True when the pictures still give the statistics of the file: a few frames spread over the clip are measured again.
bool fits(const Node& stats, const std::vector<FrameStats>& saved, bool motion, const VSAPI* api) {
  const auto frames = static_cast<int>(saved.size());
  for (int i = 0; i < kProbes; ++i) {
    const int n = probeFrame(i, frames);
    char error[256] = {};
    const VSFrame* f = api->getFrame(n, stats.get(), error, sizeof(error));
    if (!f) throw std::runtime_error(error);
    const FrameStats s = unpack(f, api);
    api->freeFrame(f);
    if (!sameStats(s, saved[static_cast<size_t>(n)], motion)) return false;
  }
  return true;
}

void create(const VSMap* in, VSMap* out, VSCore* core, const VSAPI* api) {
  const In arg(in, api);
  auto d = std::make_unique<Deblend>();
  d->clip = arg.node("clip");
  d->interp = arg.node("interp");
  d->vi = d->clip.info();
  d->frames = d->vi.numFrames;
  need(isYuv(d->vi), kClipError);
  need(d->frames >= kMinFrames, "clip must have at least 5 frames");
  Node dclip = arg.node("dclip");
  if (!dclip) dclip = d->clip.share();
  need(isYuv(dclip.info()), kDclipError);
  need(dclip.info().numFrames == d->frames, kDclipLengthError);
  if (d->interp) {
    need(vsh::isSameVideoInfo(&d->interp.info(), &d->vi), kInterpError);
  }

  Settings s;
  const std::string omode = arg.text("omode", "6");
  need(parseOmode(omode, s, d->variant), kOmodeError);
  need(!s.pp || d->vi.format.sampleType == stInteger, kFloatError);
  s.mode = static_cast<int>(inRange(arg.number("mode", 2), -4, 4, kModeError));
  s.thresh = arg.real("thresh", 16.0);
  const int bsize = static_cast<int>(inRange(arg.number("bsize", 32), 8, 256, kBsizeError));
  const bool denoise = inRange(arg.number("denoise", 0), 0, 1, "denoise must be 0 or 1") != 0;
  if (arg.number("show", 0) != 0) d->shownMode = omode;
  d->kernels = selectKernels(static_cast<int>(inRange(arg.number("opt", -1), -1, 5, kOptError)));
  need(d->kernels != nullptr, kOptError);

  const bool resolve = !s.pp && s.omode == 6;
  const int64_t num = arg.number("fpsnum", 0), den = arg.number("fpsden", 1);
  need(num >= 0 && den > 0, kRateError);
  if (resolve) need(d->vi.fpsNum > 0 && d->vi.fpsDen > 0, kNoRateError);
  const double sourceRate = d->vi.fpsNum > 0 ? static_cast<double>(d->vi.fpsNum) / static_cast<double>(d->vi.fpsDen) : 25.0;
  const double targetRate = num > 0 ? static_cast<double>(num) / static_cast<double>(den) : nearestLowerRate(sourceRate);
  s.cadence = cadence(sourceRate, targetRate, resolve);
  d->decimation = decimation(s.cadence, d->vi.fpsNum, d->vi.fpsDen, d->frames);
  if (s.cadence.decimates()) {
    d->vi.fpsNum = d->decimation.fpsNum;
    d->vi.fpsDen = d->decimation.fpsDen;
    d->vi.numFrames = d->decimation.frames;
    need(d->vi.numFrames > 0, "clip is too short for this frame rate");
  }
  d->thresh = std::fabs(s.thresh) + 0.01;
  d->picture = {d->vi.width, d->vi.height, bitsOf(d->vi.format), d->vi.format.subSamplingW, d->vi.format.subSamplingH, d->vi.format.numPlanes};

  d->statsPath = arg.text("statsfile", "");
  // a file serves every omode without pp, so it needs the motion metric in any case
  const bool motion = !s.pp && (s.omode == 6 || !d->statsPath.empty());
  d->motion = motion;
  const VSVideoInfo& measured = dclip.info();
  const bool chroma = s.mode < 0 && measured.format.numPlanes == 3;  // Gray has none
  DetectionSettings ds;
  ds.width = measured.width;
  ds.height = measured.height;
  ds.bits = bitsOf(measured.format);
  ds.subW = measured.format.subSamplingW;
  ds.subH = measured.format.subSamplingH;
  ds.frames = measured.numFrames;
  ds.bsize = bsize;
  ds.chroma = chroma;
  ds.pp = s.pp;
  ds.motion = motion;
  ds.denoise = denoise;
  d->stats = statistics(dclip, d->frames, ds, *d->kernels, core, api);
  d->timeline = std::make_unique<Timeline>(s, d->frames);
  if (!d->statsPath.empty()) {
    const VSVideoInfo& v = dclip.info();
    d->statsKey = {d->frames, v.width, v.height, static_cast<int32_t>(api->queryVideoFormatID(v.format.colorFamily, v.format.sampleType,
                   v.format.bitsPerSample, v.format.subSamplingW, v.format.subSamplingH, core)), bsize, chroma, s.pp, denoise};
    std::vector<FrameStats> saved;
    if (readStats(d->statsPath, d->statsKey, saved) && fits(d->stats, saved, motion, api)) {
      for (int k = 0; k < d->frames; ++k) d->timeline->store(k, saved[static_cast<size_t>(k)]);
      d->statsPath.clear();
    }
    if (!d->statsPath.empty() && !canWriteStats(d->statsPath)) throw std::runtime_error(kStatsError + d->statsPath);
  }

  std::vector<VSFilterDependency> deps = {{d->clip.get(), rpGeneral}, {d->stats.get(), rpGeneral}};
  if (d->interp) deps.push_back({d->interp.get(), rpGeneral});
  const VSVideoInfo vi = d->vi;
  const Node result(api->createVideoFilter2("DeblendS", &vi, deblendGetFrame, deblendFree, fmParallel, deps.data(), static_cast<int>(deps.size()), d.get(), core), api);
  need(static_cast<bool>(result), "cannot create the filter");
  d.release();
  api->mapSetNode(out, "clip", result.get(), maAppend);
}

void VS_CC deblendCreate(const VSMap* in, VSMap* out, void*, VSCore* core, const VSAPI* api) {
  try {
    create(in, out, core, api);
  } catch (const std::exception& e) {
    api->mapSetError(out, (std::string("DeblendS: ") + e.what()).c_str());
  }
}

}  // namespace

VS_EXTERNAL_API(void) VapourSynthPluginInit2(VSPlugin* plugin, const VSPLUGINAPI* vspapi) {
  vspapi->configPlugin("com.selur.deblends", "deblends", "Removes blended frames (after sRestore), version " DEBLENDS_VERSION,
                       VS_MAKE_VERSION(DEBLENDS_VERSION_MAJOR, DEBLENDS_VERSION_MINOR), VAPOURSYNTH_API_VERSION, 0, plugin);
  vspapi->registerFunction("DeblendS",
                           "clip:vnode;dclip:vnode:opt;interp:vnode:opt;omode:data:opt;mode:int:opt;thresh:float:opt;bsize:int:opt;"
                           "fpsnum:int:opt;fpsden:int:opt;denoise:int:opt;statsfile:data:opt;show:int:opt;opt:int:opt;",
                           "clip:vnode;", deblendCreate, nullptr, plugin);
}
