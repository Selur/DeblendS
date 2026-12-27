// SPDX-License-Identifier: MIT
// VapourSynth interface (API 4): deblends.DeblendS.
//
// The detection pictures come from core filters chained when the filter is created. An internal node measures them and
// packs the numbers into a tiny frame, so the core calculates them for many frames in parallel and caches them. The
// output filter feeds them to the decision logic strictly in order and then requests only the pictures it shows.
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
#include "core/picture.hpp"
#include "statsfile.hpp"
#include "version.hpp"

using namespace deblends;

namespace {

constexpr int kMinFrames = 5;
constexpr int kLookAhead = 8;   // decisions fetched beyond the wanted frame, the shown frame can lie a little ahead
constexpr int kScanBlock = 256;  // statistics requested at once while catching up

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

// Calls functions of the core plugins and unwraps the resulting clip.
class Chain {
 public:
  Chain(VSCore* core, const VSAPI* api) : core_(core), api_(api) {}

  class Args {
   public:
    explicit Args(const VSAPI* api) : api_(api), map_(api->createMap()) {}
    ~Args() { api_->freeMap(map_); }
    Args(const Args&) = delete;
    Args& operator=(const Args&) = delete;
    Args& clip(const char* key, const Node& node) {
      api_->mapSetNode(map_, key, node.get(), maAppend);
      return *this;
    }
    Args& number(const char* key, int64_t value) {
      api_->mapSetInt(map_, key, value, maAppend);
      return *this;
    }
    Args& text(const char* key, const char* value) {
      api_->mapSetData(map_, key, value, -1, dtUtf8, maAppend);
      return *this;
    }
    const VSMap* get() const { return map_; }

   private:
    const VSAPI* api_;
    VSMap* map_;
  };

  Args args() const { return Args(api_); }
  Node call(const char* plugin, const char* function, const Args& args) const {
    VSMap* out = api_->invoke(api_->getPluginByID(plugin, core_), function, args.get());
    if (const char* error = api_->mapGetError(out)) {
      const std::string message = std::string(function) + ": " + error;
      api_->freeMap(out);
      throw std::runtime_error(message);
    }
    Node result(api_->mapGetNode(out, "clip", 0, nullptr), api_);
    api_->freeMap(out);
    return result;
  }
  Node std(const char* function, const Args& args) const { return call(VSH_STD_PLUGIN_ID, function, args); }
  Node resize(const char* function, const Args& args) const { return call(VSH_RESIZE_PLUGIN_ID, function, args); }

  Node trim(const Node& clip, int first) const { return std("Trim", args().clip("clip", clip).number("first", first)); }
  Node plane(const Node& clip, int plane) const {
    return std("ShufflePlanes", args().clip("clips", clip).number("planes", plane).number("colorfamily", cfGray));
  }
  Node bilinear(const Node& clip, int size) const {
    return resize("Bilinear", args().clip("clip", clip).number("width", size).number("height", size));
  }

 private:
  VSCore* core_;
  const VSAPI* api_;
};

int bitsOf(const VSVideoFormat& f) { return f.bitsPerSample; }

PlaneIn readPlane(const VSFrame* f, int plane, const VSAPI* api) { return {api->getReadPtr(f, plane), api->getStride(f, plane)}; }
PlaneOut writePlane(VSFrame* f, int plane, const VSAPI* api) { return {api->getWritePtr(f, plane), api->getStride(f, plane)}; }

// ---------------------------------------------------------------------------------------------------------------------
// RemoveGrain 2 + 12 for the detection clip

struct Denoise {
  Node clip;
  bool chroma = false;
};

const VSFrame* VS_CC denoiseGetFrame(int n, int reason, void* data, void**, VSFrameContext* ctx, VSCore* core, const VSAPI* api) {
  const auto* d = static_cast<const Denoise*>(data);
  if (reason == arInitial) {
    api->requestFrameFilter(n, d->clip.get(), ctx);
    return nullptr;
  }
  if (reason != arAllFramesReady) return nullptr;
  const VSFrame* src = api->getFrameFilter(n, d->clip.get(), ctx);
  const VSVideoFormat* f = api->getVideoFrameFormat(src);
  const VSFrame* from[3] = {nullptr, src, src};
  const int planes[3] = {0, 1, 2};
  if (d->chroma) from[1] = from[2] = nullptr;
  VSFrame* dst = api->newVideoFrame2(f, api->getFrameWidth(src, 0), api->getFrameHeight(src, 0), from, planes, src, core);
  for (int p = 0; p < f->numPlanes; ++p) {
    if (from[p]) continue;
    removeGrain(readPlane(src, p, api), writePlane(dst, p, api), api->getFrameWidth(src, p), api->getFrameHeight(src, p), bitsOf(*f));
  }
  api->freeFrame(src);
  return dst;
}

void VS_CC denoiseFree(void* data, VSCore*, const VSAPI*) { delete static_cast<Denoise*>(data); }

Node denoised(const Node& clip, bool chroma, VSCore* core, const VSAPI* api) {
  auto d = std::make_unique<Denoise>();
  d->clip = clip.share();
  d->chroma = chroma;
  const VSFilterDependency deps[] = {{clip.get(), rpStrictSpatial}};
  VSNode* node = api->createVideoFilter2("DeblendSDenoise", &clip.info(), denoiseGetFrame, denoiseFree, fmParallel, deps, 1, d.get(), core);
  if (!node) throw std::runtime_error("cannot create the denoise filter");
  d.release();
  return {node, api};
}

// ---------------------------------------------------------------------------------------------------------------------
// Statistics: one frame of sizeof(FrameStats) bytes per source frame

struct Stats {
  Node blend;
  Node diff;
  Node small;  // empty = the motion metric is not needed
};

int clamped(int n, const Node& node) { return std::min(n, node.info().numFrames - 1); }

const VSFrame* VS_CC statsGetFrame(int n, int reason, void* data, void**, VSFrameContext* ctx, VSCore* core, const VSAPI* api) {
  const auto* d = static_cast<const Stats*>(data);
  const int b = clamped(n, d->blend), f = clamped(n, d->diff);
  if (reason == arInitial) {
    api->requestFrameFilter(b, d->blend.get(), ctx);
    api->requestFrameFilter(f, d->diff.get(), ctx);
    if (d->small) {
      api->requestFrameFilter(clamped(n, d->small), d->small.get(), ctx);
      api->requestFrameFilter(clamped(n + 2, d->small), d->small.get(), ctx);
    }
    return nullptr;
  }
  if (reason != arAllFramesReady) return nullptr;

  FrameStats s;
  const VSFrame* frame = api->getFrameFilter(b, d->blend.get(), ctx);
  Range r = minMax(readPlane(frame, 0, api), api->getFrameWidth(frame, 0), api->getFrameHeight(frame, 0));
  s.blendMin = r.min;
  s.blendMax = r.max;
  api->freeFrame(frame);
  frame = api->getFrameFilter(f, d->diff.get(), ctx);
  s.diffMax = minMax(readPlane(frame, 0, api), api->getFrameWidth(frame, 0), api->getFrameHeight(frame, 0)).max;
  api->freeFrame(frame);
  if (d->small) {
    frame = api->getFrameFilter(clamped(n, d->small), d->small.get(), ctx);
    const VSFrame* later = api->getFrameFilter(clamped(n + 2, d->small), d->small.get(), ctx);
    s.motion = motionMetric(readPlane(frame, 0, api), readPlane(later, 0, api), api->getFrameWidth(frame, 0), api->getFrameHeight(frame, 0));
    api->freeFrame(frame);
    api->freeFrame(later);
  }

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

// The filter chain of srestore. dclip: any YUV format.
Node statistics(const Chain& chain, const Node& dclip, int frames, int bsize, int mode, bool pp, bool motion, bool denoise, VSCore* core,
                const VSAPI* api) {
  constexpr double kReach = 12.0;
  const bool chroma = mode < 0;
  Node c = denoise ? denoised(dclip, chroma, core, api) : dclip.share();
  // resize scales frames flagged as interlaced field by field, which would change the statistics
  c = chain.std("SetFieldBased", chain.args().clip("clip", c).number("value", 0));
  const VSVideoFormat& f = c.info().format;
  if (!(f.colorFamily == cfYUV && f.sampleType == stInteger && f.bitsPerSample == 8 && f.subSamplingW == 1 && f.subSamplingH == 1)) {
    c = chain.resize("Bicubic", chain.args().clip("clip", c).number("format", pfYUV420P8));
  }
  const int width = static_cast<int>(c.info().width / 2 / kReach + 4) * 4;
  const int height = static_cast<int>(c.info().height / 2 / kReach + 4) * 4;
  c = chain.trim(chain.resize("Point", chain.args().clip("clip", c).number("width", width).number("height", height)), 2);

  Node small = chain.plane(c, 0);
  if (chroma) {
    const Node u = chain.plane(c, 1), v = chain.plane(c, 2);
    const Node uv = chain.std("StackHorizontal", chain.args().clip("clips", u).clip("clips", v));
    small = chain.std("StackVertical", chain.args().clip("clips", uv).clip("clips", small));
  }
  // half the contrast for the pp metric, which squares the differences
  const Node base = pp ? chain.std("Expr", chain.args().clip("clips", small).text("expr", "x 0.5 * 64 +")) : small.share();
  const Node diff = chain.std("MakeDiff", chain.args().clip("clipa", base).clip("clipb", chain.trim(base, 1)));
  const Node diff1 = chain.trim(diff, 1);

  Node blend;
  if (pp) {
    const Node around = chain.std("MergeDiff", chain.args().clip("clipa", diff).clip("clipb", chain.trim(diff, 2)));
    blend = chain.std("Expr", chain.args().clip("clips", diff1).clip("clips", around).text("expr", "x y - dup * 3 * x y + 256 - dup * - 128 +"));
  } else {
    blend = chain.std("Expr", chain.args().clip("clips", diff).clip("clips", diff1).text("expr",
                      "x 128 - y 128 - * 0 > x 128 - abs y 128 - abs < x 128 - 128 x - * y 128 - 128 y - * ? "
                      "x y + 256 - dup * ? 0.25 * 128 +"));
  }

  Chain::Args lut(api);
  lut.clip("clip", diff1);
  for (int x = 0; x < 256; ++x) {
    lut.number("lut", std::max<int64_t>(roundAway(std::pow(static_cast<double>(std::abs(x - 128)), 1.1) - 1), 0));
  }

  auto d = std::make_unique<Stats>();
  d->blend = chain.bilinear(blend, bsize);
  d->diff = chain.bilinear(chain.std("Lut", lut), bsize);
  if (motion) d->small = std::move(small);

  VSVideoInfo vi{};
  api->queryVideoFormat(&vi.format, cfGray, stInteger, 8, 0, 0, core);
  vi.width = static_cast<int>(sizeof(FrameStats));
  vi.height = 1;
  vi.numFrames = frames;
  const VSFilterDependency deps[] = {{d->blend.get(), rpGeneral}, {d->diff.get(), rpGeneral}, {d->small.get(), rpGeneral}};
  VSNode* node = api->createVideoFilter2("DeblendSStats", &vi, statsGetFrame, statsFree, fmParallel, deps, motion ? 3 : 2, d.get(), core);
  if (!node) throw std::runtime_error("cannot create the statistics filter");
  d.release();
  return {node, api};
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
  double thresh = 0;
  Decimation decimation;

  std::string statsPath;  // empty = no file, or already written
  StatsKey statsKey;

  mutable std::mutex mutex;  // guards everything below
  std::unique_ptr<Timeline> timeline;
  std::vector<FrameStats> collected;  // only with a statistics file to write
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

// Requests either the pictures for source frame n or the next statistics that are missing for its decision.
void advance(int n, Deblend* d, void** frameData, VSFrameContext* ctx, const VSAPI* api) {
  Choice choice;
  int first = 0;
  bool ready = false;
  {
    const std::lock_guard<std::mutex> lock(d->mutex);
    ready = d->timeline->resolve(n, choice);
    first = d->timeline->known();
  }
  if (ready) {
    keep(frameData, choice);
    requestPictures(choice, d, ctx, api);
    return;
  }
  const int last = std::min({std::max(n, first) + kLookAhead, first + kScanBlock, d->frames - 1});
  frameData[0] = reinterpret_cast<void*>(static_cast<intptr_t>(kCollect));
  frameData[1] = reinterpret_cast<void*>(static_cast<intptr_t>(first));
  frameData[2] = reinterpret_cast<void*>(static_cast<intptr_t>(last));
  for (int k = first; k <= last; ++k) api->requestFrameFilter(k, d->stats.get(), ctx);
}

// Hands the statistics that arrived to the decision logic, as far as no other request has done so already.
void collect(Deblend* d, void** frameData, VSFrameContext* ctx, VSCore* core, const VSAPI* api) {
  const auto last = static_cast<int>(reinterpret_cast<intptr_t>(frameData[2]));
  std::vector<FrameStats> finished;
  std::string path;
  {
    const std::lock_guard<std::mutex> lock(d->mutex);
    for (int k = d->timeline->known(); k <= last; ++k) {
      const VSFrame* f = api->getFrameFilter(k, d->stats.get(), ctx);
      const FrameStats s = unpack(f, api);
      api->freeFrame(f);
      d->timeline->push(s);
      if (!d->statsPath.empty()) d->collected.push_back(s);
    }
    if (!d->statsPath.empty() && d->timeline->known() == d->frames) {
      path.swap(d->statsPath);
      finished.swap(d->collected);
    }
  }
  if (!path.empty() && !writeStats(path, d->statsKey, finished)) {
    api->logMessage(mtWarning, ("DeblendS: cannot write the statistics file " + path).c_str(), core);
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
    PlaneIn planes[4][3];
    PlaneOut target[3];
    for (int p = 0; p < 3; ++p) {
      for (int i = 0; i < 4; ++i) planes[i][p] = readPlane(in[i], p, api);
      target[p] = writePlane(out, p, api);
    }
    rebuild(d->variant, d->picture, planes[0], planes[1], planes[2], planes[3], target);
  } else {
    for (int p = 0; p < 3; ++p) {
      merge(readPlane(in[0], p, api), readPlane(in[1], p, api), writePlane(out, p, api), api->getFrameWidth(out, p),
            api->getFrameHeight(out, p), bitsOf(f));
    }
  }
  for (int i = 0; i < count; ++i) api->freeFrame(in[i]);
  return out;
}

const VSFrame* VS_CC deblendGetFrame(int n, int reason, void* data, void** frameData, VSFrameContext* ctx, VSCore* core, const VSAPI* api) {
  auto* d = static_cast<Deblend*>(data);
  const int source = d->decimation.source(n);
  if (reason == arInitial) {
    advance(source, d, frameData, ctx, api);
    return nullptr;
  }
  if (reason != arAllFramesReady) return nullptr;
  if (reinterpret_cast<intptr_t>(frameData[0]) == kCollect) {
    collect(d, frameData, ctx, core, api);
    advance(source, d, frameData, ctx, api);
    return nullptr;
  }

  const Choice c = kept(frameData);
  VSFrame* out = render(c, d, ctx, core, api);
  VSMap* props = api->getFramePropertiesRW(out);
  api->mapSetInt(props, "DeblendTarget", c.target, maReplace);
  api->mapSetInt(props, "DeblendUseMec", c.merge, maReplace);
  api->mapSetInt(props, "DeblendIsBlend", c.blend, maReplace);
  api->mapSetInt(props, "DeblendUsePP", c.rebuild, maReplace);
  api->mapSetFloat(props, "DeblendThr", d->thresh, maReplace);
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
  return vsh::isConstantVideoFormat(&vi) && f.colorFamily == cfYUV &&
         (f.sampleType == stInteger ? f.bitsPerSample <= 16 : f.bitsPerSample == 32);
}

// True when the pictures still give the statistics of the file: a few frames spread over the clip are measured again.
bool fits(const Node& stats, const std::vector<FrameStats>& saved, bool motion, const VSAPI* api) {
  constexpr int kProbes = 5;
  const auto frames = static_cast<int>(saved.size());
  for (int i = 0; i < kProbes; ++i) {
    const int n = static_cast<int>(static_cast<int64_t>(frames - 1) * (2 * i + 1) / (2 * kProbes));
    char error[256] = {};
    const VSFrame* f = api->getFrame(n, stats.get(), error, sizeof(error));
    if (!f) throw std::runtime_error(error);
    const FrameStats s = unpack(f, api);
    api->freeFrame(f);
    const FrameStats& old = saved[static_cast<size_t>(n)];
    if (s.blendMin != old.blendMin || s.blendMax != old.blendMax || s.diffMax != old.diffMax || (motion && s.motion != old.motion)) return false;
  }
  return true;
}

void create(const VSMap* in, VSMap* out, VSCore* core, const VSAPI* api) {
  const In arg(in, api);
  const Chain chain(core, api);
  auto d = std::make_unique<Deblend>();
  d->clip = arg.node("clip");
  d->interp = arg.node("interp");
  d->vi = d->clip.info();
  d->frames = d->vi.numFrames;
  need(isYuv(d->vi), "clip must be YUV with a constant format, 8 to 16 bit integer or 32 bit float");
  need(d->frames >= kMinFrames, "clip must have at least 5 frames");
  Node dclip = arg.node("dclip");
  if (!dclip) dclip = d->clip.share();
  need(isYuv(dclip.info()), "dclip must be YUV with a constant format, 8 to 16 bit integer or 32 bit float");
  need(dclip.info().numFrames >= kMinFrames, "dclip must have at least 5 frames");
  if (d->interp) {
    need(vsh::isSameVideoInfo(&d->interp.info(), &d->vi), "interp must have the format and size of clip");
  }

  Settings s;
  const std::string omode = arg.text("omode", "6");
  if (omode.size() == 3 && omode[0] == 'p' && omode[1] == 'p' && omode[2] >= '0' && omode[2] <= '3') {
    s.pp = true;
    d->variant = omode[2] - '0';
  } else {
    need(omode.size() == 1 && omode[0] >= '1' && omode[0] <= '6', "omode must be \"1\" to \"6\" or \"pp0\" to \"pp3\"");
    s.omode = omode[0] - '0';
  }
  need(!s.pp || d->vi.format.sampleType == stInteger, "omode pp0 to pp3 needs integer samples");
  s.mode = static_cast<int>(inRange(arg.number("mode", 2), -4, 4, "mode must be between -4 and 4"));
  s.thresh = arg.real("thresh", 16.0);
  const int bsize = static_cast<int>(inRange(arg.number("bsize", 32), 8, 256, "bsize must be between 8 and 256"));
  const bool denoise = inRange(arg.number("denoise", 0), 0, 1, "denoise must be 0 or 1") != 0;
  const bool show = arg.number("show", 0) != 0;

  const bool resolve = !s.pp && s.omode == 6;
  const int64_t num = arg.number("fpsnum", 0), den = arg.number("fpsden", 1);
  need(num >= 0 && den > 0, "fpsnum and fpsden must be positive");
  if (resolve) need(d->vi.fpsNum > 0 && d->vi.fpsDen > 0, "omode 6 needs a clip with a constant frame rate");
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
  d->picture = {d->vi.width, d->vi.height, bitsOf(d->vi.format), d->vi.format.subSamplingW, d->vi.format.subSamplingH};

  d->statsPath = arg.text("statsfile", "");
  // a file serves every omode without pp, so it needs the motion metric in any case
  const bool motion = !s.pp && (s.omode == 6 || !d->statsPath.empty());
  d->stats = statistics(chain, dclip, d->frames, bsize, s.mode, s.pp, motion, denoise, core, api);
  d->timeline = std::make_unique<Timeline>(s, d->frames);
  if (!d->statsPath.empty()) {
    const VSVideoInfo& v = dclip.info();
    d->statsKey = {d->frames, v.width, v.height, static_cast<int32_t>(api->queryVideoFormatID(v.format.colorFamily, v.format.sampleType,
                   v.format.bitsPerSample, v.format.subSamplingW, v.format.subSamplingH, core)), bsize, s.mode < 0, s.pp, denoise};
    std::vector<FrameStats> saved;
    if (readStats(d->statsPath, d->statsKey, saved) && fits(d->stats, saved, motion, api)) {
      for (const FrameStats& f : saved) d->timeline->push(f);
      d->statsPath.clear();
    }
  }

  std::vector<VSFilterDependency> deps = {{d->clip.get(), rpGeneral}, {d->stats.get(), rpGeneral}};
  if (d->interp) deps.push_back({d->interp.get(), rpGeneral});
  const VSVideoInfo vi = d->vi;
  Node result(api->createVideoFilter2("DeblendS", &vi, deblendGetFrame, deblendFree, fmParallel, deps.data(), static_cast<int>(deps.size()), d.get(), core), api);
  need(static_cast<bool>(result), "cannot create the filter");
  d.release();
  if (show) {
    Chain::Args text(api);
    text.clip("clip", result);
    for (const char* prop : {"DeblendTarget", "DeblendUseMec", "DeblendIsBlend", "DeblendUsePP", "DeblendThr"}) text.text("props", prop);
    result = chain.call(VSH_TEXT_PLUGIN_ID, "FrameProps", text);
  }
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
                           "fpsnum:int:opt;fpsden:int:opt;denoise:int:opt;statsfile:data:opt;show:int:opt;",
                           "clip:vnode;", deblendCreate, nullptr, plugin);
}
