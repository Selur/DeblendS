// SPDX-License-Identifier: MIT
// Which source frame is shown for every frame: the decision logic of sRestore, a state machine.
#pragma once

#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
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

// What one frame hands on to the next, apart from the statistics: the place in the rhythm of the blends.
struct Position {
  double offs = 0;
  int64_t lpos = 0;
  int64_t ldet = -100;
};

// The branches a step took on its way to the next position. With equal branches the next offs is either the old one plus a
// constant or a constant. Every branch condition is monotonic in offs as long as the ones before it are equal, so equal
// branches at both ends of a range mean equal branches everywhere in between.
struct Branches {
  int64_t pos = 0;
  int64_t turns = 0;
  int wrap = 0;
  int limit = 0;
  bool operator==(const Branches& o) const { return pos == o.pos && turns == o.turns && wrap == o.wrap && limit == o.limit; }
};

class Decider {
 public:
  explicit Decider(const Settings& settings, int start = 0) : s_(settings), thr_(std::fabs(settings.thresh) + 0.01), n_(start) {}

  // Decision for the next frame.
  Decision next(const FrameStats& stats) {
    push(stats);
    return step(position_, nullptr);
  }

  // The parts of next(): take in the statistics of the next frame, then decide it from any position. repeat: whether the
  // position before had detected the same frame, instead of comparing ldet.
  void push(const FrameStats& stats);
  Decision step(Position& p, Branches* branches, const bool* repeat = nullptr) const;

  int64_t frame() const { return n_; }  // the next one
  bool anchored(int64_t n) const;       // the position of this frame does not depend on lpos
  void setPosition(const Position& p) { position_ = p; }
  const Position& position() const { return position_; }

  static constexpr int kHistory = 8;  // frames the statistics are looked at

 private:
  static void shift(double (&history)[kHistory], double value, int size, bool first);

  Settings s_;
  double thr_;
  int64_t n_;
  bool filled_ = false;
  Position position_;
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

// The decisions of a clip in any order, always those of a run from frame 0 on.
//
// Without a cadence a decision depends on the last frames only. With one, the position is carried on from frame to frame.
// To start in the middle, a run-up follows all positions that are possible there; clear blends pull them together, and once
// a single one is left it is the one of the run from frame 0. If they do not meet, the run-up starts further back.
class Timeline {
 public:
  Timeline(const Settings& settings, int frames);

  // Choice for frame n. False: the statistics of the frames first..last are needed before, as far as has() is false.
  bool resolve(int n, Choice& choice, int& first, int& last);

  void store(int n, const FrameStats& stats);
  bool has(int n) const { return have_[static_cast<size_t>(n)] != 0; }
  const std::vector<FrameStats>& stats() const { return stats_; }
  int missing() const { return frames_ - stored_; }  // frames without statistics

 private:
  static constexpr int kNear = 256;        // up to this distance the last run is continued
  static constexpr int kFirstRunUp = 128;  // doubled as long as the positions do not meet
  static constexpr int kLastRunUp = 16384;
  static constexpr int kBlock = 256;       // statistics asked for at once
  static constexpr int kAhead = 8;

  bool decide(int n, int& first, int& last);
  bool lacking(int from, int to, int& first, int& last) const;
  bool meet(int from, int to, std::unique_ptr<Decider>& decider) const;
  void record(int n, const Decision& d);

  Settings s_;
  int frames_;
  bool cadence_;
  int stored_ = 0;
  std::vector<FrameStats> stats_;
  std::vector<uint8_t> have_;
  std::vector<Decision> decisions_;
  std::vector<uint8_t> decided_;
  std::map<int, Decider> runs_;  // by the frame each one decides next
  int failedFor_ = -1;           // run-ups up to failedLength_ do not meet before this frame
  int failedLength_ = 0;
};

}  // namespace deblends
