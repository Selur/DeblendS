// SPDX-License-Identifier: MIT
// Statistics of the frames: every frame is reduced to a small 8 bit picture, a few of these give the numbers of one frame.
// The results equal the filter chain of deblendS.py in VapourSynth (resize, std), so both hosts decide alike.
#pragma once

#include <cstdint>
#include <vector>

#include "core/decision.hpp"
#include "core/picture.hpp"

namespace deblends {

struct DetectionSettings {
  int width = 0;  // of the clip that is measured
  int height = 0;
  int bits = 8;  // 8..16, 32 = float
  int subW = 1;
  int subH = 1;
  int frames = 0;
  int bsize = 32;
  bool chroma = false;   // U and V take part
  bool pp = false;       // measure for the pp modes
  bool motion = true;    // the motion metric is needed
  bool denoise = false;  // RemoveGrain 2 + 12 first
};

// One pass of a resizer to 14 bit weights.
struct Filter {
  int size = 0;  // weights per output sample
  std::vector<int> start;
  std::vector<int32_t> weights;
};

class Detection {
 public:
  explicit Detection(const DetectionSettings& settings);

  // Size of the small picture, one plane without padding.
  int width() const { return width_; }
  int height() const { return height_; }

  // Reduces a frame. fullRange: value range of the frame.
  void shrink(const PlaneIn (&planes)[3], bool fullRange, uint8_t* out, const Kernels& k) const;

  // Source frames whose small pictures measure() needs for frame n: first..last, at most kWindow.
  static constexpr int kWindow = 5;
  void window(int n, int& first, int& last) const;
  // small[i]: picture of source frame first + i
  FrameStats measure(int n, const uint8_t* const* small) const;

 private:
  void shrinkPlane(PlaneIn in, int plane, bool fullRange, uint8_t* out, int stride) const;
  Range reduced(const uint8_t* plane) const;

  DetectionSettings s_;
  int lumaWidth_ = 0;
  int lumaHeight_ = 0;
  int width_ = 0;
  int height_ = 0;
  std::vector<int> columns_[2];  // source positions of the point resizer, luma and chroma
  std::vector<int> rows_[2];
  Filter acrossChroma_;  // to 4:2:0; empty = no change
  Filter downChroma_;
  Filter across_;  // to the square the extremes are taken from
  Filter down_;
  bool acrossFirst_ = false;
  uint8_t curve_[256] = {};
};

}  // namespace deblends
