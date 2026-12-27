// SPDX-License-Identifier: MIT
#include "core/detection.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <type_traits>

namespace deblends {

namespace {

constexpr double kReach = 12.0;

template <typename T>
const T* row(PlaneIn p, int y) {
  return reinterpret_cast<const T*>(static_cast<const uint8_t*>(p.data) + y * p.stride);
}

int32_t roundEven(double v) { return static_cast<int32_t>(std::nearbyint(v)); }
int32_t limit(int32_t v, int32_t peak) { return std::min(std::max(v, 0), peak); }
int32_t shiftEven(int32_t v, int shift) { return (v + (1 << (shift - 1)) - 1 + ((v >> shift) & 1)) >> shift; }

double triangle(double x) { return std::max(0.0, 1.0 - std::fabs(x)); }
// b = 0, c = 0.5
double cubic(double x) {
  x = std::fabs(x);
  if (x < 1.0) return 1.0 + x * x * (-2.5 + x * 1.5);
  if (x < 2.0) return 2.0 + x * (-4.0 + x * (2.5 + x * -0.5));
  return 0.0;
}

// The filter of the resizer in VapourSynth: weights in 14 bit with the rounding error carried on, edges mirrored.
// shift: offset in source samples.
Filter makeFilter(int source, int target, bool useCubic, double shift) {
  const double scale = static_cast<double>(target) / source;
  const double step = std::min(scale, 1.0);
  const int taps = std::max(static_cast<int>(std::ceil((useCubic ? 2.0 : 1.0) / step)) * 2, 1);
  Filter f;
  std::vector<std::vector<int32_t>> all;
  for (int i = 0; i < target; ++i) {
    const double pos = (i + 0.5) / scale + shift;
    const double begin = std::floor(pos - taps / 2.0 + 0.5) + 0.5;
    std::vector<double> weights(static_cast<size_t>(taps));
    double total = 0;
    for (int j = 0; j < taps; ++j) {
      const double x = (begin + j - pos) * step;
      weights[static_cast<size_t>(j)] = useCubic ? cubic(x) : triangle(x);
      total += weights[static_cast<size_t>(j)];
    }
    std::vector<double> samples(static_cast<size_t>(source), 0.0);
    int low = source, high = -1;
    for (int j = 0; j < taps; ++j) {
      double x = begin + j;
      x = x < 0 ? -x : x >= source ? 2.0 * source - x : x;
      const int at = std::min(std::max(static_cast<int>(std::floor(x)), 0), source - 1);
      const double w = weights[static_cast<size_t>(j)] / total;
      samples[static_cast<size_t>(at)] += w;
    }
    for (int x = 0; x < source; ++x) {
      if (samples[static_cast<size_t>(x)] == 0.0) continue;
      low = std::min(low, x);
      high = x;
    }
    std::vector<int32_t> fixed;
    double error = 0;
    int32_t sum = 0;
    for (int x = low; x <= high; ++x) {
      const double exact = samples[static_cast<size_t>(x)] * 16384;
      const int32_t v = roundEven(exact - error);
      error += v - exact;
      sum += v;
      fixed.push_back(v);
    }
    *std::max_element(fixed.begin(), fixed.end()) += 16384 - sum;
    f.start.push_back(low);
    f.size = std::max(f.size, static_cast<int>(fixed.size()));
    all.push_back(std::move(fixed));
  }
  f.weights.assign(static_cast<size_t>(f.size) * static_cast<size_t>(target), 0);
  for (int i = 0; i < target; ++i) {
    int& start = f.start[static_cast<size_t>(i)];
    // keep every window inside of the row
    const int moved = std::max(0, start + f.size - source);
    start -= moved;
    std::copy(all[static_cast<size_t>(i)].begin(), all[static_cast<size_t>(i)].end(), f.weights.begin() + static_cast<ptrdiff_t>(i) * f.size + moved);
  }
  return f;
}

int32_t rounded(int64_t sum, int32_t peak) { return static_cast<int32_t>(std::min<int64_t>(std::max<int64_t>((sum + 8192) >> 14, 0), peak)); }

// Row y of the vertical pass over the columns from..to.
template <typename Get>
void downRow(const Filter& f, int y, int from, int to, int32_t peak, int32_t* out, Get get) {
  const int32_t* w = &f.weights[static_cast<size_t>(y) * static_cast<size_t>(f.size)];
  const int start = f.start[static_cast<size_t>(y)];
  for (int x = from; x < to; ++x) {
    int64_t sum = 0;
    for (int j = 0; j < f.size; ++j) sum += static_cast<int64_t>(w[j]) * get(x, start + j);
    out[x] = rounded(sum, peak);
  }
}

int32_t acrossSample(const Filter& f, int x, const int32_t* row, int32_t peak) {
  const int32_t* w = &f.weights[static_cast<size_t>(x) * static_cast<size_t>(f.size)];
  const int32_t* p = row + f.start[static_cast<size_t>(x)];
  int64_t sum = 0;
  for (int j = 0; j < f.size; ++j) sum += static_cast<int64_t>(w[j]) * p[j];
  return rounded(sum, peak);
}

// The resizer takes the cheaper order of its two passes.
bool acrossFirst(double scaleX, double scaleY) {
  const double across = std::max(scaleX, 1.0) * 2.0 + scaleX * std::max(scaleY, 1.0);
  const double down = std::max(scaleY, 1.0) + scaleY * std::max(scaleX, 1.0) * 2.0;
  return across < down;
}

// Source positions of the point resizer. The brackets matter: exact halves depend on the rounding of this expression.
std::vector<int> positions(int source, int target, double shift) {
  const double scale = static_cast<double>(target) / source;
  std::vector<int> p;
  for (int i = 0; i < target; ++i) p.push_back(std::min(std::max(static_cast<int>(std::floor((i + 0.5) / scale + shift)), 0), source - 1));
  return p;
}

// Conversion of a sample to 8 bit.
struct To8 {
  int bits;
  bool full;
  bool chroma;
  uint8_t operator()(int32_t v) const {
    if (bits == 8) return static_cast<uint8_t>(v);
    if (!full) return static_cast<uint8_t>(std::min(shiftEven(v, bits - 8), 255));
    const auto peak = static_cast<double>((1 << bits) - 1);
    if (chroma) return static_cast<uint8_t>(limit(roundEven((v - (1 << (bits - 1))) * 255.0 / peak + 128), 255));
    return static_cast<uint8_t>(roundEven(v * 255.0 / peak));
  }
  uint8_t operator()(float v) const {
    const float scale = full ? 255.0F : chroma ? 224.0F : 219.0F;
    const float offset = chroma ? 128.0F : full ? 0.0F : 16.0F;
    const float x = v * scale + offset;
    return static_cast<uint8_t>(std::nearbyint(std::min(std::max(x, 0.0F), 255.0F)));
  }
};

}  // namespace

Detection::Detection(const DetectionSettings& settings) : s_(settings) {
  lumaWidth_ = static_cast<int>(s_.width / 2 / kReach + 4) * 4;
  lumaHeight_ = static_cast<int>(s_.height / 2 / kReach + 4) * 4;
  width_ = lumaWidth_;
  height_ = lumaHeight_ + (s_.chroma ? lumaHeight_ / 2 : 0);
  columns_[0] = positions(s_.width, lumaWidth_, 0);
  rows_[0] = positions(s_.height, lumaHeight_, 0);
  if (s_.chroma) {
    const int w = s_.width >> s_.subW, h = s_.height >> s_.subH;
    const int w420 = (s_.width + 1) / 2, h420 = (s_.height + 1) / 2;
    // chroma samples sit on the left luma sample, before and after
    if (s_.subW != 1) acrossChroma_ = makeFilter(w, w420, true, 0.5 - static_cast<double>(w) / w420 / 2);
    if (s_.subH != 1) downChroma_ = makeFilter(h, h420, true, 0);
    columns_[1] = positions(w420, lumaWidth_ / 2, 0.25 - 0.25 / (static_cast<double>(lumaWidth_ / 2) / w420));
    rows_[1] = positions(h420, lumaHeight_ / 2, 0);
  }
  across_ = makeFilter(width_, s_.bsize, false, 0);
  down_ = makeFilter(height_, s_.bsize, false, 0);
  acrossFirst_ = acrossFirst(static_cast<double>(s_.bsize) / width_, static_cast<double>(s_.bsize) / height_);
  for (int x = 0; x < 256; ++x) {
    curve_[x] = static_cast<uint8_t>(std::max<int64_t>(roundAway(std::pow(static_cast<double>(std::abs(x - 128)), 1.1) - 1), 0));
  }
}

void Detection::shrinkPlane(PlaneIn in, int plane, bool fullRange, uint8_t* out, int stride) const {
  const int kind = plane ? 1 : 0;
  const std::vector<int>&columns = columns_[kind], &lines = rows_[kind];
  const To8 to8{s_.bits, fullRange, plane != 0};
  const bool filtered = plane && (acrossChroma_.size || downChroma_.size);
  const auto each = [&](auto sample) {
    using T = decltype(sample);
    for (size_t y = 0; y < lines.size(); ++y) {
      const T* p = row<T>(in, lines[y]);
      uint8_t* o = out + static_cast<ptrdiff_t>(y) * stride;
      for (size_t x = 0; x < columns.size(); ++x) o[x] = to8(static_cast<std::conditional_t<std::is_floating_point_v<T>, float, int32_t>>(p[columns[x]]));
    }
  };
  // chroma of another subsampling: only the samples that are needed of the clip in 4:2:0
  const auto filter = [&](auto sample) {
    using T = decltype(sample);
    const int width = s_.width >> s_.subW, height = s_.height >> s_.subH;
    const int extra = s_.bits == 8 ? 8 : 0;
    const int32_t peak = s_.bits == 8 ? 65535 : (1 << s_.bits) - 1;
    const auto source = [&](int x, int y) { return static_cast<int32_t>(row<T>(in, y)[x]) << extra; };
    const double scaleX = acrossChroma_.size ? static_cast<double>((s_.width + 1) / 2) / width : 1.0;
    const double scaleY = downChroma_.size ? static_cast<double>((s_.height + 1) / 2) / height : 1.0;
    const bool across = acrossChroma_.size && downChroma_.size && acrossFirst(scaleX, scaleY);
    std::vector<int32_t> line(static_cast<size_t>(width));
    for (size_t y = 0; y < lines.size(); ++y) {
      uint8_t* o = out + static_cast<ptrdiff_t>(y) * stride;
      const int at = lines[y];
      if (!across) {
        if (downChroma_.size) {
          downRow(downChroma_, at, 0, width, peak, line.data(), source);
        } else {
          for (int x = 0; x < width; ++x) line[static_cast<size_t>(x)] = source(x, at);
        }
      }
      for (size_t x = 0; x < columns.size(); ++x) {
        int32_t v = 0;
        if (across) {
          int64_t sum = 0;
          const int32_t* w = &downChroma_.weights[static_cast<size_t>(at) * static_cast<size_t>(downChroma_.size)];
          for (int j = 0; j < downChroma_.size; ++j) {
            const int sy = downChroma_.start[static_cast<size_t>(at)] + j;
            for (int i = 0; i < acrossChroma_.size; ++i) {
              const int sx = acrossChroma_.start[static_cast<size_t>(columns[x])] + i;
              line[static_cast<size_t>(sx)] = source(sx, sy);
            }
            sum += static_cast<int64_t>(w[j]) * acrossSample(acrossChroma_, columns[x], line.data(), peak);
          }
          v = rounded(sum, peak);
        } else {
          v = acrossChroma_.size ? acrossSample(acrossChroma_, columns[x], line.data(), peak) : line[static_cast<size_t>(columns[x])];
        }
        o[x] = extra ? static_cast<uint8_t>(std::min(shiftEven(v, extra), 255)) : to8(v);
      }
    }
  };
  // the resizer filters float samples in float
  const auto filterFloat = [&]() {
    const int width = s_.width >> s_.subW;
    std::vector<float> line(static_cast<size_t>(width));
    for (size_t y = 0; y < lines.size(); ++y) {
      for (int x = 0; x < width; ++x) {
        if (downChroma_.size) {
          float sum = 0;
          for (int j = 0; j < downChroma_.size; ++j) {
            sum += static_cast<float>(downChroma_.weights[static_cast<size_t>(lines[y] * downChroma_.size + j)]) / 16384.0F *
                   row<float>(in, downChroma_.start[static_cast<size_t>(lines[y])] + j)[x];
          }
          line[static_cast<size_t>(x)] = sum;
        } else {
          line[static_cast<size_t>(x)] = row<float>(in, lines[y])[x];
        }
      }
      uint8_t* o = out + static_cast<ptrdiff_t>(y) * stride;
      for (size_t x = 0; x < columns.size(); ++x) {
        float v = line[static_cast<size_t>(acrossChroma_.size ? 0 : columns[x])];
        if (acrossChroma_.size) {
          v = 0;
          for (int i = 0; i < acrossChroma_.size; ++i) {
            v += static_cast<float>(acrossChroma_.weights[static_cast<size_t>(columns[x] * acrossChroma_.size + i)]) / 16384.0F *
                 line[static_cast<size_t>(acrossChroma_.start[static_cast<size_t>(columns[x])] + i)];
          }
        }
        o[x] = to8(v);
      }
    }
  };
  if (s_.bits == 32) {
    filtered ? filterFloat() : each(float{});
  } else if (s_.bits == 8) {
    filtered ? filter(uint8_t{}) : each(uint8_t{});
  } else {
    filtered ? filter(uint16_t{}) : each(uint16_t{});
  }
}

void Detection::shrink(const PlaneIn (&planes)[3], bool fullRange, uint8_t* out, const Kernels& k) const {
  const int bytes = s_.bits == 32 ? 4 : s_.bits > 8 ? 2 : 1;
  for (int p = 0; p < (s_.chroma ? 3 : 1); ++p) {
    PlaneIn in = planes[p];
    std::unique_ptr<uint8_t[]> clean;
    if (s_.denoise) {
      const int w = p ? s_.width >> s_.subW : s_.width, h = p ? s_.height >> s_.subH : s_.height;
      const ptrdiff_t stride = (static_cast<ptrdiff_t>(w) * bytes + 15) & ~ptrdiff_t{15};
      clean.reset(new uint8_t[static_cast<size_t>(stride) * static_cast<size_t>(h)]);
      removeGrain(in, {clean.get(), stride}, w, h, s_.bits, k);
      in = {clean.get(), stride};
    }
    // U and V side by side above Y
    uint8_t* target = p ? out + (p - 1) * (width_ / 2) : out + static_cast<ptrdiff_t>(height_ - lumaHeight_) * width_;
    shrinkPlane(in, p, fullRange, target, width_);
  }
}

// Frame n is measured on the small pictures n+2 .. n+4 (n+5 for the pp modes); at the end the last ones repeat.
void Detection::window(int n, int& first, int& last) const {
  const int count = s_.frames - 2;
  first = std::min(n, count - 2) + 2;
  last = std::min(n + 3, count - 1) + 2;
}

Range Detection::reduced(const uint8_t* plane) const {
  constexpr int32_t kPeak = 65535;
  const int size = s_.bsize;
  int32_t least = 255, most = 0;
  const auto take = [&](int32_t v) {
    v = shiftEven(v, 8);
    least = std::min(least, v);
    most = std::max(most, v);
  };
  if (acrossFirst_) {
    std::vector<int32_t> half(static_cast<size_t>(size) * static_cast<size_t>(height_)), line(static_cast<size_t>(width_)), sums(static_cast<size_t>(size));
    for (int y = 0; y < height_; ++y) {
      for (int x = 0; x < width_; ++x) line[static_cast<size_t>(x)] = plane[static_cast<ptrdiff_t>(y) * width_ + x] << 8;
      for (int x = 0; x < size; ++x) half[static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)] = acrossSample(across_, x, line.data(), kPeak);
    }
    for (int y = 0; y < size; ++y) {
      downRow(down_, y, 0, size, kPeak, sums.data(), [&](int x, int sy) { return half[static_cast<size_t>(sy) * static_cast<size_t>(size) + static_cast<size_t>(x)]; });
      for (const int32_t v : sums) take(v);
    }
    return {least, most};
  }
  const int w = width_;
  std::vector<int32_t> line(static_cast<size_t>(w));
  for (int y = 0; y < size; ++y) {
    // row by row; the weights are not negative and add up to 2^14, so 32 bit are enough
    std::fill(line.begin(), line.end(), 0);
    int32_t* sums = line.data();
    for (int j = 0; j < down_.size; ++j) {
      const int32_t weight = down_.weights[static_cast<size_t>(y) * static_cast<size_t>(down_.size) + static_cast<size_t>(j)] * 256;
      if (!weight) continue;
      const uint8_t* p = plane + static_cast<ptrdiff_t>(down_.start[static_cast<size_t>(y)] + j) * w;
      for (int x = 0; x < w; ++x) sums[x] += weight * p[x];
    }
    for (int x = 0; x < w; ++x) sums[x] = (sums[x] + 8192) >> 14;
    for (int x = 0; x < size; ++x) take(acrossSample(across_, x, sums, kPeak));
  }
  return {least, most};
}

FrameStats Detection::measure(int n, const uint8_t* const* small) const {
  const int count = s_.frames - 2;  // small pictures, the first is that of source frame 2
  const int base = std::min(n, count - 2);
  const auto picture = [&](int i) { return small[std::min(i, count - 1) - base]; };
  const int size = width_ * height_;
  const auto area = static_cast<size_t>(size);
  std::vector<uint8_t> d[3], result(area);

  const auto difference = [&](int i, std::vector<uint8_t>& out) {
    out.resize(area);
    const uint8_t* a = picture(std::min(i, count - 1));
    const uint8_t* b = picture(i + 1);
    uint8_t* o = out.data();
    if (s_.pp) {  // half the contrast, because the metric squares the differences
      for (int x = 0; x < size; ++x) o[x] = static_cast<uint8_t>(limit(shiftEven(a[x], 1) - shiftEven(b[x], 1) + 128, 255));
    } else {
      for (int x = 0; x < size; ++x) o[x] = static_cast<uint8_t>(limit(a[x] - b[x] + 128, 255));
    }
  };

  FrameStats s;
  // blend clip
  const int i = s_.pp ? std::min(n, count - 2) : std::min(n, count - 1);
  const auto at = [&](int k) { return std::min(k, count - 1); };
  difference(at(i), d[0]);
  difference(at(i + 1), d[1]);
  uint8_t* o = result.data();
  const uint8_t* p = d[0].data();
  const uint8_t* q = d[1].data();
  if (s_.pp) {
    difference(at(i + 2), d[2]);
    const uint8_t* r = d[2].data();
    for (int x = 0; x < size; ++x) {
      const int32_t around = limit(p[x] + r[x] - 128, 255);
      const int32_t apart = q[x] - around, sum = q[x] + around - 256;
      o[x] = static_cast<uint8_t>(limit(3 * apart * apart - sum * sum + 128, 255));
    }
  } else {
    for (int x = 0; x < size; ++x) {
      const int32_t a = p[x] - 128, b = q[x] - 128;
      const int32_t sum = a + b, small1 = std::min(a * a, b * b);
      const int32_t v = a * b > 0 ? -small1 : sum * sum;
      o[x] = static_cast<uint8_t>(shiftEven(limit(v + 512, 1020), 2));
    }
  }
  const Range range = reduced(o);
  s.blendMin = range.min;
  s.blendMax = range.max;

  // difference clip
  const int k = std::min(n, count - 2) + 1;
  if (at(i + 1) != k) {
    difference(k, d[1]);
    q = d[1].data();
  }
  for (int x = 0; x < size; ++x) o[x] = curve_[q[x]];
  s.diffMax = reduced(o).max;

  if (s_.motion) {
    const PlaneIn a{picture(std::min(n, count - 1)), width_}, b{picture(n + 2), width_};
    s.motion = motionMetric(a, b, width_, height_);
  }
  return s;
}

}  // namespace deblends
