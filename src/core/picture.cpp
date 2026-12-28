// SPDX-License-Identifier: MIT
#include "core/picture.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <type_traits>
#include <vector>

#include "core/decision.hpp"

namespace deblends {

namespace {

template <typename T>
const T* row(PlaneIn p, int y) {
  return reinterpret_cast<const T*>(static_cast<const uint8_t*>(p.data) + y * p.stride);
}
template <typename T>
T* row(PlaneOut p, int y) {
  return reinterpret_cast<T*>(static_cast<uint8_t*>(p.data) + y * p.stride);
}

// Plane without padding and with undefined content.
template <typename T>
class Buffer {
 public:
  Buffer(int w, int h) : width(w), height(h), data_(new T[static_cast<size_t>(w) * static_cast<size_t>(h)]) {}
  T* line(int y) { return data_.get() + static_cast<size_t>(y) * static_cast<size_t>(width); }
  const T* line(int y) const { return data_.get() + static_cast<size_t>(y) * static_cast<size_t>(width); }
  PlaneIn in() const { return {data_.get(), static_cast<ptrdiff_t>(width * sizeof(T))}; }
  PlaneOut out() { return {data_.get(), static_cast<ptrdiff_t>(width * sizeof(T))}; }

  int width;
  int height;

 private:
  std::unique_ptr<T[]> data_;
};

template <typename T>
void gauss(PlaneIn in, PlaneOut out, int width, int height, const RowKernels<T>& k) {
  std::vector<int32_t> columns(static_cast<size_t>(width) + 2);
  for (int y = 0; y < height; ++y) {
    k.gauss(row<T>(in, std::max(y - 1, 0)), row<T>(in, y), row<T>(in, std::min(y + 1, height - 1)), row<T>(out, y), columns.data(), width);
  }
}

// Maximum of the 3x3 neighbourhood in the difference a - b.
template <typename T>
void spreadDifference(PlaneIn a, PlaneIn b, Buffer<T>& raw, Buffer<T>& out, int32_t half, int32_t peak, const RowKernels<T>& k) {
  const int width = out.width, height = out.height;
  std::vector<T> columns(static_cast<size_t>(width) + 2);
  for (int y = 0; y < height; ++y) k.difference(row<T>(a, y), row<T>(b, y), raw.line(y), half, peak, width);
  for (int y = 0; y < height; ++y) {
    k.maximum(raw.line(std::max(y - 1, 0)), raw.line(y), raw.line(std::min(y + 1, height - 1)), out.line(y), columns.data(), width);
  }
}

// Share of the first candidate's detail in the detail of both; 0 where both are flat. Detail: squared difference between a
// pixel and the mean of its neighbours.
template <typename T>
void blendMask(const Buffer<T>& first, const Buffer<T>& second, Buffer<T>& out, int32_t half, int32_t peak, const RowKernels<T>& k) {
  const int width = out.width, height = out.height;
  const auto w = static_cast<size_t>(width);
  std::vector<int32_t> columns(w + 2);
  std::vector<T> smooth(w);
  std::vector<float> squares[2] = {std::vector<float>(w), std::vector<float>(w)};
  for (int y = 0; y < height; ++y) {
    for (int i = 0; i < 2; ++i) {
      const Buffer<T>& in = i ? second : first;
      k.box(in.line(std::max(y - 1, 0)), in.line(y), in.line(std::min(y + 1, height - 1)), smooth.data(), columns.data(), width);
      k.squares(smooth.data(), in.line(y), squares[i].data(), half, peak, width);
    }
    k.share(squares[0].data(), squares[1].data(), out.line(y), peak, width);
  }
}

inline int32_t shiftEven(int32_t v, int shift) { return (v + (1 << (shift - 1)) - 1 + ((v >> shift) & 1)) >> shift; }

// Triangle filter to the chroma size, samples left aligned across and centred down, edges mirrored.
template <typename T>
Buffer<T> chromaMask(const Buffer<T>& in, int subW, int subH, int bits, const RowKernels<T>& kernels) {
  const int rx = 1 << subW, ry = 1 << subH;
  const int width = in.width >> subW, height = in.height >> subH;
  const auto mirror = [](int i, int size) {
    if (i < 0) i = -i - 1;
    if (i >= size) i = 2 * size - i - 1;
    return std::min(std::max(i, 0), size - 1);
  };
  // rounded after each pass like the resizer, which works on 16 bit for 8 bit samples and rounds those to even at the end
  const int shiftV = subH ? 2 * subH + 1 : 0, shiftH = 2 * subW;
  const int extra = bits == 8 ? 8 : 0;
  const auto round = [](int32_t v, int shift) { return (v + (1 << shift >> 1)) >> shift; };
  std::vector<int32_t> down(static_cast<size_t>(in.width));
  Buffer<T> out(width, height);
  for (int y = 0; y < height; ++y) {
    std::fill(down.begin(), down.end(), 0);
    if (subH) {
      for (int j = 0; j < 2 * ry; ++j) {
        const int32_t weight = j < ry ? 2 * j + 1 : 4 * ry - 2 * j - 1;
        kernels.weigh(in.line(mirror(y * ry + j - ry / 2, in.height)), down.data(), weight, extra, in.width);
      }
    } else {
      kernels.weigh(in.line(y), down.data(), 1, extra, in.width);
    }
    int32_t* p = down.data();
    const int w = in.width;
    for (int x = 0; x < w; ++x) p[x] = round(p[x], shiftV);
    T* o = out.line(y);
    for (int x = 0; x < width; ++x) {
      int32_t sum = 0;
      if (subW == 1 && x > 0) {
        sum = p[2 * x - 1] + 2 * p[2 * x] + p[2 * x + 1];
      } else {
        for (int j = 1 - rx; j < rx; ++j) sum += (rx - std::abs(j)) * p[mirror(x * rx + j, w)];
      }
      sum = round(sum, shiftH);
      o[x] = static_cast<T>(extra ? shiftEven(sum, extra) : sum);
    }
  }
  return out;
}

template <typename T>
void rebuildPlanes(int variant, const Picture& f, const PlaneIn (&previous)[3], const PlaneIn (&current)[3], const PlaneIn (&next)[3],
                   const PlaneIn (&next2)[3], const PlaneOut (&out)[3], const RowKernels<T>& k) {
  const int32_t peak = (1 << f.bits) - 1;
  const int32_t half = 1 << (f.bits - 1);
  const int w = f.width, h = f.height;
  const int widths[3] = {w, w >> f.subW, w >> f.subW}, heights[3] = {h, h >> f.subH, h >> f.subH};
  if (variant == 0) {
    for (int p = 0; p < f.planes; ++p) {
      for (int y = 0; y < heights[p]; ++y) {
        k.around(row<T>(previous[p], y), row<T>(current[p], y), row<T>(next[p], y), row<T>(next2[p], y), row<T>(out[p], y), peak, widths[p]);
      }
    }
    return;
  }

  std::vector<Buffer<T>> first, second;  // the frame without the previous one, the next frame without the one after it
  for (int p = 0; p < f.planes; ++p) {
    first.emplace_back(widths[p], heights[p]);
    second.emplace_back(widths[p], heights[p]);
    for (int y = 0; y < heights[p]; ++y) {
      k.extrapolate(row<T>(current[p], y), row<T>(previous[p], y), first.back().line(y), peak, widths[p]);
      k.extrapolate(row<T>(next[p], y), row<T>(next2[p], y), second.back().line(y), peak, widths[p]);
    }
  }

  Buffer<T> mask(w, h), smooth(w, h);
  if (variant >= 2) blendMask(first[0], second[0], mask, half, peak, k);
  if (variant != 2) {
    Buffer<T> raw(w, h), before(w, h), after(w, h);
    spreadDifference(previous[0], current[0], raw, before, half, peak, k);
    spreadDifference(next[0], next2[0], raw, after, half, peak, k);
    for (int y = 0; y < h; ++y) {
      if (variant == 1) {
        k.differenceMask(before.line(y), after.line(y), mask.line(y), f.bits, w);
      } else {
        // the blend mask counts only where the difference mask is undecided
        k.differenceMask(before.line(y), after.line(y), raw.line(y), f.bits, w);
        k.decide(raw.line(y), mask.line(y), peak, w);
      }
    }
  }
  gauss<T>(mask.in(), smooth.out(), w, h, k);

  const auto combine = [&](int p, const Buffer<T>& m, PlaneOut target) {
    for (int y = 0; y < heights[p]; ++y) k.masked(first[p].line(y), second[p].line(y), m.line(y), row<T>(target, y), f.bits, widths[p]);
  };
  combine(0, smooth, out[0]);
  if (f.planes == 1) return;
  if (variant == 1) {
    Buffer<T> even(widths[1], heights[1]);
    std::fill_n(even.line(0), static_cast<size_t>(widths[1]) * static_cast<size_t>(heights[1]), static_cast<T>(half));
    combine(1, even, out[1]);
    combine(2, even, out[2]);
    return;
  }
  const bool sub = f.subW || f.subH;
  const Buffer<T> reduced = sub ? chromaMask(smooth, f.subW, f.subH, f.bits, k) : Buffer<T>(1, 1);
  const Buffer<T>& chroma = sub ? reduced : smooth;
  for (int p = 1; p < 3; ++p) {
    if (variant == 2) {
      combine(p, chroma, out[p]);
    } else {
      Buffer<T> merged(widths[p], heights[p]);
      combine(p, chroma, merged.out());
      gauss<T>(merged.in(), out[p], widths[p], heights[p], k);
    }
  }
}

// Float versions of the kernels removeGrain() needs.
void clipFloat(const float* a, const float* b, const float* c, float* o, int width) {
  for (int x = 0; x < width; ++x) {
    float v[8] = {a[x - 1], a[x], a[x + 1], b[x - 1], b[x + 1], c[x - 1], c[x], c[x + 1]};
    std::sort(v, v + 8);
    o[x] = std::min(std::max(b[x], v[1]), v[6]);
  }
}
void blurFloat(const float* a, const float* b, const float* c, float* o, int width) {
  for (int x = 0; x < width; ++x) {
    o[x] = (a[x - 1] + a[x + 1] + c[x - 1] + c[x + 1] + 2 * (a[x] + b[x - 1] + b[x + 1] + c[x]) + 4 * b[x]) / 16;
  }
}

template <typename T, typename Clip, typename Blur>
void removeGrainPlane(PlaneIn in, PlaneOut out, int width, int height, Clip clip, Blur blur) {
  if (width < 2 || height < 2) {
    for (int y = 0; y < height; ++y) std::copy_n(row<T>(in, y), width, row<T>(out, y));
    return;
  }
  // rows with one mirrored pixel on each side; the three rows of a window take turns
  const auto w = static_cast<size_t>(width);
  std::vector<T> store[3] = {std::vector<T>(w + 2), std::vector<T>(w + 2), std::vector<T>(w + 2)};
  const auto pass = [&](PlaneIn source, PlaneOut target, auto filter) {
    const auto fill = [&](int y) {
      const T* p = row<T>(source, y);
      std::vector<T>& line = store[y % 3];
      std::copy_n(p, w, line.begin() + 1);
      line[0] = p[1];
      line[w + 1] = p[w - 2];
    };
    const auto at = [&](int y) { return store[y % 3].data() + 1; };
    fill(0);
    for (int y = 0; y < height; ++y) {
      if (y + 1 < height) fill(y + 1);
      filter(at(y ? y - 1 : 1), at(y), at(y + 1 < height ? y + 1 : height - 2), row<T>(target, y), width);
    }
  };
  Buffer<T> clipped(width, height);
  pass(in, clipped.out(), clip);
  pass(clipped.in(), out, blur);
}

}  // namespace

Range minMax(PlaneIn p, int width, int height) {
  uint8_t least = 255, most = 0;
  for (int y = 0; y < height; ++y) {
    const uint8_t* s = row<uint8_t>(p, y);
    for (int x = 0; x < width; ++x) {
      least = std::min(least, s[x]);
      most = std::max(most, s[x]);
    }
  }
  return {least, most};
}

double motionMetric(PlaneIn a, PlaneIn b, int width, int height) {
  int64_t sum = 0;
  for (int y = 0; y < height; ++y) {
    const uint8_t* pa = row<uint8_t>(a, y);
    const uint8_t* pb = row<uint8_t>(b, y);
    int32_t line = 0;
    for (int x = 0; x < width; ++x) line += std::abs(pa[x] - pb[x]);
    sum += line;
  }
  // the way std.PlaneStats and the script calculate it, digit for digit
  const double share = static_cast<double>(sum) / static_cast<double>(static_cast<int64_t>(width) * height * 255);
  return share * 255.0 + kMagicOffset;
}

void merge(PlaneIn a, PlaneIn b, PlaneOut out, int width, int height, int bits, const Kernels& k) {
  for (int y = 0; y < height; ++y) {
    if (bits == 32) {
      const float* pa = row<float>(a, y);
      const float* pb = row<float>(b, y);
      float* o = row<float>(out, y);
      for (int x = 0; x < width; ++x) o[x] = pa[x] + (pb[x] - pa[x]) * 0.5F;
    } else if (bits == 8) {
      k.u8.merge(row<uint8_t>(a, y), row<uint8_t>(b, y), row<uint8_t>(out, y), width);
    } else {
      k.u16.merge(row<uint16_t>(a, y), row<uint16_t>(b, y), row<uint16_t>(out, y), width);
    }
  }
}

void rebuild(int variant, const Picture& format, const PlaneIn (&previous)[3], const PlaneIn (&current)[3],
             const PlaneIn (&next)[3], const PlaneIn (&next2)[3], const PlaneOut (&out)[3], const Kernels& k) {
  if (format.bits == 8) {
    rebuildPlanes<uint8_t>(variant, format, previous, current, next, next2, out, k.u8);
  } else {
    rebuildPlanes<uint16_t>(variant, format, previous, current, next, next2, out, k.u16);
  }
}

void removeGrain(PlaneIn in, PlaneOut out, int width, int height, int bits, const Kernels& k) {
  if (bits == 32) {
    removeGrainPlane<float>(in, out, width, height, clipFloat, blurFloat);
  } else if (bits == 8) {
    removeGrainPlane<uint8_t>(in, out, width, height, k.u8.clip, k.u8.blur);
  } else {
    removeGrainPlane<uint16_t>(in, out, width, height, k.u16.clip, k.u16.blur);
  }
}

}  // namespace deblends
