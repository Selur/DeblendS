// SPDX-License-Identifier: MIT
#include "core/picture.hpp"

#include <algorithm>
#include <cmath>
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

// Plane without padding.
template <typename T>
struct Buffer {
  int width;
  int height;
  std::vector<T> data;
  Buffer(int w, int h) : width(w), height(h), data(static_cast<size_t>(w) * static_cast<size_t>(h)) {}
  T* line(int y) { return data.data() + static_cast<size_t>(y) * static_cast<size_t>(width); }
  const T* line(int y) const { return data.data() + static_cast<size_t>(y) * static_cast<size_t>(width); }
  PlaneIn in() const { return {data.data(), static_cast<ptrdiff_t>(width * sizeof(T))}; }
};

// v / 2^shift, ties to even; v >= 0.
inline int32_t shiftEven(int32_t v, int shift) {
  const int32_t half = 1 << (shift - 1);
  const int32_t odd = (v >> shift) & 1;
  return (v + half - 1 + odd) >> shift;
}

// Ties to even for 0 <= v < 2^22, in a form compilers vectorize; needs strict floating point.
inline int32_t nearestEven(float v) {
  constexpr float kShift = 8388608.0F;
  return static_cast<int32_t>((v + kShift) - kShift);
}

// by value: references as of std::min keep MSVC from vectorizing
template <typename V>
inline V low(V a, V b) {
  return a < b ? a : b;
}
template <typename V>
inline V high(V a, V b) {
  return a > b ? a : b;
}
inline int32_t limit(int32_t v, int32_t peak) { return low(high(v, 0), peak); }

// 3x3 sums of a row with its neighbours a and c, edges repeated, divided by 8 (all neighbours) or 16 (1 2 1), ties to even.
template <typename T, bool kGauss>
void convolveRow(const T* a, const T* b, const T* c, T* __restrict o, int32_t* __restrict columns, int32_t* __restrict middle, int width) {
  // columns: one entry more on both sides
  int32_t* k = columns + 1;
  if constexpr (kGauss) {
    for (int x = 0; x < width; ++x) k[x] = a[x] + 2 * b[x] + c[x];
  } else {
    for (int x = 0; x < width; ++x) k[x] = a[x] + b[x] + c[x];
    for (int x = 0; x < width; ++x) middle[x] = b[x];
  }
  k[-1] = k[0];
  k[width] = k[width - 1];
  if constexpr (kGauss) {
    for (int x = 0; x < width; ++x) o[x] = static_cast<T>(shiftEven(k[x - 1] + 2 * k[x] + k[x + 1], 4));
  } else {
    for (int x = 0; x < width; ++x) o[x] = static_cast<T>(shiftEven(k[x - 1] + k[x] + k[x + 1] - middle[x], 3));
  }
}

template <typename T, bool kGauss>
void convolve(PlaneIn in, PlaneOut out, int width, int height) {
  std::vector<int32_t> columns(static_cast<size_t>(width) + 2), middle(static_cast<size_t>(width));
  for (int y = 0; y < height; ++y) {
    convolveRow<T, kGauss>(row<T>(in, std::max(y - 1, 0)), row<T>(in, y), row<T>(in, std::min(y + 1, height - 1)), row<T>(out, y),
                           columns.data(), middle.data(), width);
  }
}

template <typename T>
void maximum(const Buffer<T>& in, Buffer<T>& out) {
  const int w = in.width;
  std::vector<T> columns(static_cast<size_t>(w) + 2);
  T* __restrict k = columns.data() + 1;
  for (int y = 0; y < in.height; ++y) {
    const T* a = in.line(std::max(y - 1, 0));
    const T* b = in.line(y);
    const T* c = in.line(std::min(y + 1, in.height - 1));
    for (int x = 0; x < w; ++x) k[x] = high(high(a[x], b[x]), c[x]);
    k[-1] = k[0];
    k[w] = k[w - 1];
    T* __restrict o = out.line(y);
    for (int x = 0; x < w; ++x) o[x] = high(high(k[x - 1], k[x]), k[x + 1]);
  }
}

// 2 * a - b
template <typename T>
void extrapolate(PlaneIn a, PlaneIn b, Buffer<T>& out, int32_t peak) {
  const int w = out.width;  // a member would be read again after every write
  for (int y = 0; y < out.height; ++y) {
    const T* pa = row<T>(a, y);
    const T* pb = row<T>(b, y);
    T* __restrict o = out.line(y);
    for (int x = 0; x < w; ++x) o[x] = static_cast<T>(limit(2 * pa[x] - pb[x], peak));
  }
}

// a - b around the middle of the range
template <typename T>
void difference(PlaneIn a, PlaneIn b, Buffer<T>& out, int32_t half, int32_t peak) {
  const int w = out.width;  // a member would be read again after every write
  for (int y = 0; y < out.height; ++y) {
    const T* pa = row<T>(a, y);
    const T* pb = row<T>(b, y);
    T* __restrict o = out.line(y);
    for (int x = 0; x < w; ++x) o[x] = static_cast<T>(limit(pa[x] - pb[x] + half, peak));
  }
}

// Share of the first candidate's detail in the detail of both; 0 where both are flat. Detail: squared difference between a
// pixel and the mean of its neighbours.
template <typename T>
void blendMask(const Buffer<T>& first, const Buffer<T>& second, Buffer<T>& out, int32_t half, int32_t peak) {
  const int width = out.width, height = out.height;
  const auto w = static_cast<size_t>(width);
  std::vector<int32_t> columns(w + 2), middle(w);
  std::vector<T> smooth(w);
  std::vector<float> squares[2] = {std::vector<float>(w), std::vector<float>(w)};
  const auto scale = static_cast<float>(peak);
  for (int y = 0; y < height; ++y) {
    for (int i = 0; i < 2; ++i) {
      const Buffer<T>& in = i ? second : first;
      const T* p = in.line(y);
      convolveRow<T, false>(in.line(std::max(y - 1, 0)), p, in.line(std::min(y + 1, height - 1)), smooth.data(), columns.data(), middle.data(), width);
      const T* m = smooth.data();
      float* __restrict o = squares[i].data();
      for (int x = 0; x < width; ++x) {
        const auto d = static_cast<float>(limit(m[x] - p[x] + half, peak) - half);
        o[x] = d * d;
      }
    }
    const float* a = squares[0].data();
    const float* b = squares[1].data();
    T* __restrict o = out.line(y);
    // squares are whole numbers: with an empty sum the numerator is 0 as well
    for (int x = 0; x < width; ++x) o[x] = static_cast<T>(nearestEven(a[x] / high(a[x] + b[x], 1.0F) * scale));
  }
}

// Compares the differences before (a) and after (b) the frame.
template <typename T>
void differenceMask(const Buffer<T>& a, const Buffer<T>& b, Buffer<T>& out, int bits, int32_t peak) {
  const int w = out.width;  // a member would be read again after every write
  const int32_t small = 4 << (bits - 8);
  const auto gain = static_cast<float>(200 << (bits - 8));
  const auto offset = static_cast<float>(28 << (bits - 8));
  const auto top = static_cast<float>(peak);
  for (int y = 0; y < out.height; ++y) {
    const T* pa = a.line(y);
    const T* pb = b.line(y);
    T* __restrict o = out.line(y);
    for (int x = 0; x < w; ++x) {
      const int32_t p = pa[x], q = pb[x];
      const float v = static_cast<float>(p) / static_cast<float>(high(p + q, 1)) * gain + offset;
      int32_t m = nearestEven(low(v, top));
      m = (q * 2 < p) & (q < small) ? peak : m;
      m = ((p * 2 < q) & (p < small)) | (p + q == 0) ? 0 : m;
      o[x] = static_cast<T>(m);
    }
  }
}

// a where the mask is 0, b where it is peak
template <typename T>
void maskedMerge(const Buffer<T>& a, const Buffer<T>& b, const Buffer<T>& mask, PlaneOut out, int bits) {
  const int w = a.width;
  const uint32_t peak = (1U << bits) - 1;
  for (int y = 0; y < a.height; ++y) {
    const T* pa = a.line(y);
    const T* pb = b.line(y);
    const T* pm = mask.line(y);
    T* __restrict o = row<T>(out, y);
    for (int x = 0; x < w; ++x) {
      const uint32_t m = pm[x];
      const uint32_t v = pa[x] * (peak - m) + pb[x] * m + peak / 2 + 1;
      o[x] = static_cast<T>((v + (v >> bits)) >> bits);  // the exact quotient by peak
    }
  }
}

// Triangle filter to the chroma size, samples left aligned across and centred down, edges mirrored.
template <typename T>
Buffer<T> chromaMask(const Buffer<T>& in, int subW, int subH, int bits) {
  const int rx = 1 << subW, ry = 1 << subH;
  const int w = in.width;
  const int width = w >> subW, height = in.height >> subH;
  const auto mirror = [](int i, int size) {
    if (i < 0) i = -i - 1;
    if (i >= size) i = 2 * size - i - 1;
    return std::min(std::max(i, 0), size - 1);
  };
  // rounded after each pass like the resizer, which works on 16 bit for 8 bit samples and rounds those to even at the end
  const int shiftV = subH ? 2 * subH + 1 : 0, shiftH = 2 * subW;
  const int extra = bits == 8 ? 8 : 0;
  const auto round = [](int32_t v, int shift) { return (v + (1 << shift >> 1)) >> shift; };
  Buffer<int32_t> down(in.width, height);
  for (int y = 0; y < height; ++y) {
    int32_t* __restrict o = down.line(y);
    if (!subH) {
      const T* p = in.line(y);
      for (int x = 0; x < w; ++x) o[x] = p[x] << extra;
      continue;
    }
    for (int k = 0; k < 2 * ry; ++k) {
      const T* p = in.line(mirror(y * ry + k - ry / 2, in.height));
      const int32_t weight = k < ry ? 2 * k + 1 : 4 * ry - 2 * k - 1;
      for (int x = 0; x < w; ++x) o[x] += weight * (p[x] << extra);
    }
    for (int x = 0; x < w; ++x) o[x] = round(o[x], shiftV);
  }
  Buffer<T> out(width, height);
  for (int y = 0; y < height; ++y) {
    const int32_t* p = down.line(y);
    T* __restrict o = out.line(y);
    for (int x = 0; x < width; ++x) {
      if (subW == 1 && x > 0) {
        const int32_t sum = (p[2 * x - 1] + 2 * p[2 * x] + p[2 * x + 1] + 2) >> 2;
        o[x] = static_cast<T>(extra ? shiftEven(sum, extra) : sum);
        continue;
      }
      int32_t sum = 0;
      for (int k = 1 - rx; k < rx; ++k) sum += (rx - std::abs(k)) * p[mirror(x * rx + k, in.width)];
      sum = round(sum, shiftH);
      o[x] = static_cast<T>(extra ? shiftEven(sum, extra) : sum);
    }
  }
  return out;
}

template <typename T>
void rebuildPlanes(int variant, const Picture& f, const PlaneIn (&previous)[3], const PlaneIn (&current)[3], const PlaneIn (&next)[3],
                   const PlaneIn (&next2)[3], const PlaneOut (&out)[3]) {
  const int32_t peak = (1 << f.bits) - 1;
  const int32_t half = 1 << (f.bits - 1);
  if (variant == 0) {
    for (int p = 0; p < 3; ++p) {
      const int w = p ? f.width >> f.subW : f.width, h = p ? f.height >> f.subH : f.height;
      for (int y = 0; y < h; ++y) {
        const T *a = row<T>(previous[p], y), *b = row<T>(current[p], y), *c = row<T>(next[p], y), *d = row<T>(next2[p], y);
        T* __restrict o = row<T>(out[p], y);
        for (int x = 0; x < w; ++x) {
          const int32_t v = limit(2 * (b[x] + c[x]) - a[x] - d[x], 2 * peak);
          o[x] = static_cast<T>(shiftEven(v, 1));
        }
      }
    }
    return;
  }

  const int w = f.width, h = f.height;
  Buffer<T> mask(w, h), smooth(w, h);
  std::vector<Buffer<T>> first, second;  // the frame without the previous one, the next frame without the one after it
  for (int p = 0; p < 3; ++p) {
    const int pw = p ? w >> f.subW : w, ph = p ? h >> f.subH : h;
    first.emplace_back(pw, ph);
    second.emplace_back(pw, ph);
    extrapolate(current[p], previous[p], first.back(), peak);
    extrapolate(next[p], next2[p], second.back(), peak);
  }

  if (variant == 2 || variant == 3) blendMask(first[0], second[0], mask, half, peak);
  if (variant == 1 || variant == 3) {
    Buffer<T> raw(w, h), before(w, h), after(w, h), byDifference(w, h);
    difference(previous[0], current[0], raw, half, peak);
    maximum(raw, before);
    difference(next[0], next2[0], raw, half, peak);
    maximum(raw, after);
    differenceMask(before, after, byDifference, f.bits, peak);
    if (variant == 1) {
      mask = std::move(byDifference);
    } else {
      // the blend mask counts only where the difference mask is undecided
      for (int y = 0; y < h; ++y) {
        const T* pd = byDifference.line(y);
        T* __restrict o = mask.line(y);
        for (int x = 0; x < w; ++x) {
          const int32_t m = o[x], d = pd[x];
          o[x] = static_cast<T>((m > 0) & (m < peak) & ((d == 0) | (d == peak)) ? d : m);
        }
      }
    }
  }
  convolve<T, true>(mask.in(), {smooth.data.data(), mask.in().stride}, w, h);

  maskedMerge(first[0], second[0], smooth, out[0], f.bits);
  if (variant == 1) {
    Buffer<T> even(first[1].width, first[1].height);
    std::fill(even.data.begin(), even.data.end(), static_cast<T>(half));
    for (int p = 1; p < 3; ++p) maskedMerge(first[p], second[p], even, out[p], f.bits);
    return;
  }
  const Buffer<T> chroma = f.subW || f.subH ? chromaMask(smooth, f.subW, f.subH, f.bits) : smooth;
  for (int p = 1; p < 3; ++p) {
    if (variant == 2) {
      maskedMerge(first[p], second[p], chroma, out[p], f.bits);
      continue;
    }
    Buffer<T> merged(chroma.width, chroma.height);
    maskedMerge(first[p], second[p], chroma, {merged.data.data(), merged.in().stride}, f.bits);
    convolve<T, true>(merged.in(), out[p], chroma.width, chroma.height);
  }
}

template <typename T>
void mergePlane(PlaneIn a, PlaneIn b, PlaneOut out, int width, int height) {
  for (int y = 0; y < height; ++y) {
    const T* pa = row<T>(a, y);
    const T* pb = row<T>(b, y);
    T* __restrict o = row<T>(out, y);
    for (int x = 0; x < width; ++x) {
      if constexpr (std::is_floating_point_v<T>) {
        o[x] = pa[x] + (pb[x] - pa[x]) * 0.5F;
      } else {
        o[x] = static_cast<T>((pa[x] + pb[x] + 1) >> 1);
      }
    }
  }
}

template <typename T>
void removeGrainPlane(PlaneIn in, PlaneOut out, int width, int height) {
  if (width < 2 || height < 2) {
    for (int y = 0; y < height; ++y) std::copy_n(row<T>(in, y), width, row<T>(out, y));
    return;
  }
  // rows with one mirrored pixel on each side
  const auto w = static_cast<size_t>(width);
  const auto fill = [&](const T* p, std::vector<T>& line) {
    std::copy_n(p, w, line.begin() + 1);
    line[0] = p[1];
    line[w + 1] = p[w - 2];
  };
  const auto mirror = [&](int y) { return y < 0 ? 1 : y >= height ? height - 2 : y; };
  std::vector<T> above(w + 2), here(w + 2), below(w + 2);

  // limit every pixel to the second smallest and second largest of its neighbours
  Buffer<T> clipped(width, height);
  for (int y = 0; y < height; ++y) {
    fill(row<T>(in, mirror(y - 1)), above);
    fill(row<T>(in, y), here);
    fill(row<T>(in, mirror(y + 1)), below);
    const T *a = above.data() + 1, *b = here.data() + 1, *c = below.data() + 1;
    T* __restrict o = clipped.line(y);
    for (int x = 0; x < width; ++x) {
      T min1 = low(a[x - 1], a[x]), min2 = high(a[x - 1], a[x]);
      T max1 = min2, max2 = min1;
      const auto take = [&](T v) {
        min2 = low(min2, high(min1, v));
        min1 = low(min1, v);
        max2 = high(max2, low(max1, v));
        max1 = high(max1, v);
      };
      take(a[x + 1]);
      take(b[x - 1]);
      take(b[x + 1]);
      take(c[x - 1]);
      take(c[x]);
      take(c[x + 1]);
      o[x] = low(high(b[x], min2), max2);
    }
  }
  for (int y = 0; y < height; ++y) {
    fill(clipped.line(mirror(y - 1)), above);
    fill(clipped.line(y), here);
    fill(clipped.line(mirror(y + 1)), below);
    const T *a = above.data() + 1, *b = here.data() + 1, *c = below.data() + 1;
    T* __restrict o = row<T>(out, y);
    for (int x = 0; x < width; ++x) {
      const auto sum = a[x - 1] + a[x + 1] + c[x - 1] + c[x + 1] + 2 * (a[x] + b[x - 1] + b[x + 1] + c[x]) + 4 * b[x];
      if constexpr (std::is_floating_point_v<T>) {
        o[x] = sum / 16;
      } else {
        o[x] = static_cast<T>((sum + 8) >> 4);
      }
    }
  }
}

}  // namespace

Range minMax(PlaneIn p, int width, int height) {
  uint8_t least = 255, most = 0;
  for (int y = 0; y < height; ++y) {
    const uint8_t* s = row<uint8_t>(p, y);
    for (int x = 0; x < width; ++x) {
      least = low(least, s[x]);
      most = high(most, s[x]);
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

void merge(PlaneIn a, PlaneIn b, PlaneOut out, int width, int height, int bits) {
  if (bits == 32) {
    mergePlane<float>(a, b, out, width, height);
  } else if (bits == 8) {
    mergePlane<uint8_t>(a, b, out, width, height);
  } else {
    mergePlane<uint16_t>(a, b, out, width, height);
  }
}

void rebuild(int variant, const Picture& format, const PlaneIn (&previous)[3], const PlaneIn (&current)[3],
             const PlaneIn (&next)[3], const PlaneIn (&next2)[3], const PlaneOut (&out)[3]) {
  if (format.bits == 8) {
    rebuildPlanes<uint8_t>(variant, format, previous, current, next, next2, out);
  } else {
    rebuildPlanes<uint16_t>(variant, format, previous, current, next, next2, out);
  }
}

void removeGrain(PlaneIn in, PlaneOut out, int width, int height, int bits) {
  if (bits == 32) {
    removeGrainPlane<float>(in, out, width, height);
  } else if (bits == 8) {
    removeGrainPlane<uint8_t>(in, out, width, height);
  } else {
    removeGrainPlane<uint16_t>(in, out, width, height);
  }
}

}  // namespace deblends
