// SPDX-License-Identifier: MIT
#include "core/overlay.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>

namespace deblends {

namespace {

constexpr int kGlyphWidth = 5;
constexpr int kGlyphHeight = 7;
constexpr int kCellWidth = 6;
constexpr int kCellHeight = 9;

struct Glyph {
  char c;
  uint8_t rows[kGlyphHeight];  // 5 bits each, the highest one is on the left
};

// Only the characters describe() uses.
constexpr Glyph kFont[] = {
    {'0', {14, 17, 19, 21, 25, 17, 14}}, {'1', {4, 12, 4, 4, 4, 4, 14}},      {'2', {14, 17, 1, 2, 4, 8, 31}},
    {'3', {31, 2, 4, 2, 1, 17, 14}},     {'4', {2, 6, 10, 18, 31, 2, 2}},     {'5', {31, 16, 30, 1, 1, 17, 14}},
    {'6', {6, 8, 16, 30, 17, 17, 14}},   {'7', {31, 1, 2, 4, 8, 8, 8}},       {'8', {14, 17, 17, 14, 17, 17, 14}},
    {'9', {14, 17, 17, 15, 1, 2, 12}},   {':', {0, 12, 12, 0, 12, 12, 0}},    {'+', {0, 4, 4, 31, 4, 4, 0}},
    {'-', {0, 0, 0, 31, 0, 0, 0}},       {'.', {0, 0, 0, 0, 0, 12, 12}},      {'(', {2, 4, 8, 8, 8, 4, 2}},
    {')', {8, 4, 2, 2, 2, 4, 8}},        {'a', {0, 0, 14, 1, 15, 17, 15}},    {'b', {16, 16, 22, 25, 17, 17, 30}},
    {'c', {0, 0, 14, 16, 16, 17, 14}},   {'d', {1, 1, 13, 19, 17, 17, 15}},   {'e', {0, 0, 14, 17, 31, 16, 14}},
    {'f', {6, 9, 8, 28, 8, 8, 8}},       {'g', {0, 15, 17, 17, 15, 1, 14}},   {'h', {16, 16, 22, 25, 17, 17, 17}},
    {'i', {4, 0, 12, 4, 4, 4, 14}},      {'x', {0, 0, 17, 10, 4, 10, 17}},
    {'l', {12, 4, 4, 4, 4, 4, 14}},      {'m', {0, 0, 26, 21, 21, 17, 17}},   {'n', {0, 0, 22, 25, 17, 17, 17}},
    {'o', {0, 0, 14, 17, 17, 17, 14}},   {'p', {0, 0, 30, 17, 30, 16, 16}},   {'r', {0, 0, 22, 25, 16, 16, 16}},
    {'s', {0, 0, 14, 16, 14, 1, 30}},    {'t', {8, 8, 28, 8, 8, 9, 6}},       {'y', {0, 0, 17, 17, 15, 1, 14}},
};

const Glyph* find(char c) {
  for (const Glyph& g : kFont) {
    if (g.c == c) return &g;
  }
  return nullptr;
}

template <typename T>
void fill(const PlaneOut& plane, int x, int y, int width, int height, T value) {
  for (int row = 0; row < height; ++row) {
    std::fill_n(reinterpret_cast<T*>(static_cast<uint8_t*>(plane.data) + (y + row) * plane.stride) + x, width, value);
  }
}

template <typename T>
void draw(const PlaneOut (&planes)[3], const Picture& f, const std::vector<std::string>& lines, T white, T black, T neutral) {
  const int scale = std::max(1, f.height / 360);
  const int left = 8 * scale, top = 8 * scale;
  size_t longest = 0;
  for (const std::string& line : lines) longest = std::max(longest, line.size());
  // a multiple of 4, so that the box ends on whole chroma samples
  const int width = std::min(((static_cast<int>(longest) * kCellWidth + 4) * scale + 3) & ~3, (f.width - left) & ~3);
  const int height = std::min(((static_cast<int>(lines.size()) * kCellHeight + 4) * scale + 3) & ~3, (f.height - top) & ~3);
  if (width <= 0 || height <= 0) return;
  fill(planes[0], left, top, width, height, black);
  for (int p = 1; p < f.planes; ++p) fill(planes[p], left >> f.subW, top >> f.subH, width >> f.subW, height >> f.subH, neutral);

  for (size_t i = 0; i < lines.size(); ++i) {
    for (size_t k = 0; k < lines[i].size(); ++k) {
      const Glyph* g = find(lines[i][k]);
      if (!g) continue;
      for (int row = 0; row < kGlyphHeight; ++row) {
        for (int column = 0; column < kGlyphWidth; ++column) {
          if (!((g->rows[row] >> (kGlyphWidth - 1 - column)) & 1)) continue;
          const int x = (static_cast<int>(k) * kCellWidth + column + 2) * scale;
          const int y = (static_cast<int>(i) * kCellHeight + row + 3) * scale;
          if (x + scale <= width && y + scale <= height) fill(planes[0], left + x, top + y, scale, scale, white);
        }
      }
    }
  }
}

}  // namespace

std::vector<std::string> describe(int n, const std::string& omode, const Choice& c, double thresh, const FrameStats& stats, bool motion) {
  const auto yes = [](bool b) { return std::string(b ? "yes" : "no"); };
  char target[64], thr[32], moved[32];
  std::snprintf(target, sizeof(target), "target: %d (offset %+d)", c.target, c.target - n);
  std::snprintf(thr, sizeof(thr), "thr:    %.2f", thresh);
  std::vector<std::string> lines = {"frame:  " + std::to_string(n), "omode:  " + omode,          target, "blend:  " + yes(c.blend),
                                    "mec:    " + yes(c.merge),      "pp:     " + yes(c.rebuild), thr,
                                    "min:    " + std::to_string(stats.blendMin), "max:    " + std::to_string(stats.blendMax),
                                    "diff:   " + std::to_string(stats.diffMax)};
  if (motion) {
    std::snprintf(moved, sizeof(moved), "motion: %.2f", stats.motion);
    lines.push_back(moved);
  }
  return lines;
}

void drawText(const PlaneOut (&planes)[3], const Picture& format, const std::vector<std::string>& lines) {
  if (format.bits == 32) {
    draw<float>(planes, format, lines, 1.0F, 0.0F, 0.0F);
  } else if (format.bits == 8) {
    draw<uint8_t>(planes, format, lines, 235, 16, 128);
  } else {
    const int shift = format.bits - 8;
    draw<uint16_t>(planes, format, lines, static_cast<uint16_t>(235 << shift), static_cast<uint16_t>(16 << shift), static_cast<uint16_t>(128 << shift));
  }
}

}  // namespace deblends
