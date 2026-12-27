// SPDX-License-Identifier: MIT
// Which source frame is shown for every frame: the decision logic of sRestore, a state machine that depends on all
// earlier frames and is therefore advanced strictly in order.
#pragma once

#include <cstdint>
#include <vector>

#include "core/cadence.hpp"

namespace deblends {

// Statistics of one frame, measured on small 8 bit pictures.
struct FrameStats {
  int blendMin = 0;     // blend clip: low = blend
  int blendMax = 0;     // blend clip: high = clear frame
  int diffMax = 0;      // difference to the next frame
  double motion = 1.0;  // mean difference over two frames in 8 bit steps + 1/64, only for omode 6
};

constexpr double kMagicOffset = 1.0 / 64.0;

struct Settings {
  Cadence cadence;
  double thresh = 16.0;  // the sign is irrelevant
  int mode = 2;          // -4..4, negative = chroma takes part in the detection
  int omode = 6;         // 1..6, irrelevant with pp
  bool pp = false;       // rebuild blends instead of replacing them
};

struct Decision {
  int target = 0;        // source frame, not limited to the clip
  bool merge = false;    // mean of the target and the frame after it
  bool blend = false;    // the frame in the centre of the detection window is a blend
  bool rebuild = false;  // pp modes: rebuild the frame, target is the frame itself
};

class Decider {
 public:
  explicit Decider(const Settings& settings);
  // Decision for the next frame.
  Decision next(const FrameStats& stats);

 private:
  // Values around the current frame, oldest first.
  static constexpr int kHistory = 8;
  static void shift(double (&history)[kHistory], double value, int size, bool first);

  Settings s_;
  double thr_;
  int64_t n_ = 0;
  double offs_ = 0;
  int64_t ldet_ = -100;
  int64_t lpos_ = 0;
  double d_[kHistory] = {};  // d43 d32 d21 d10 d01 d12 d23 d34
  double m_[kHistory] = {};  // m53 m42 m31 m20 m11 m02 m13 m24
  double b_[kHistory] = {};  // bp3 bp2 bp1 bn0 bn1 bn2 bn3
  double c_[kHistory] = {};  // cp3 cp2 cp1 cn0 cn1 cn2 cn3
};

// What is shown for a frame once all decisions it needs are known.
struct Choice {
  int target = 0;  // limited to the clip
  bool merge = false;
  bool blend = false;  // the shown frame itself is a blend
  bool rebuild = false;
};

// All decisions from frame 0 on.
class Timeline {
 public:
  Timeline(const Settings& settings, int frames) : decider_(settings), frames_(frames) {}
  void push(const FrameStats& stats) { decisions_.push_back(decider_.next(stats)); }
  int known() const { return static_cast<int>(decisions_.size()); }
  // Choice for frame n; false when more decisions are needed first.
  bool resolve(int n, Choice& choice) const;

 private:
  Decider decider_;
  int frames_;
  std::vector<Decision> decisions_;
};

}  // namespace deblends
