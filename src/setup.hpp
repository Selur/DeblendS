// SPDX-License-Identifier: MIT
// What both hosts check and derive in the same way.
#pragma once

#include <cstdint>
#include <string>

#include "core/decision.hpp"
#include "statsfile.hpp"

namespace deblends {

constexpr int kMinFrames = 5;
constexpr int kFinish = 32;  // statistics the last frame of the output adds at most to complete the file
constexpr int kProbes = 5;  // frames measured again before a statistics file is used

constexpr char kClipError[] = "clip must be YUV or Gray with a constant format, 8 to 16 bit integer or 32 bit float";
constexpr char kDclipError[] = "dclip must be YUV or Gray with a constant format, 8 to 16 bit integer or 32 bit float";
constexpr char kOmodeError[] = "omode must be \"1\" to \"6\" or \"pp0\" to \"pp3\"";
constexpr char kModeError[] = "mode must be between -4 and 4";
constexpr char kBsizeError[] = "bsize must be between 8 and 256";
constexpr char kOptError[] = "opt must be -1 (automatic) to 5 and available on this processor";
constexpr char kRateError[] = "fpsnum and fpsden must be positive";
constexpr char kNoRateError[] = "omode 6 needs a clip with a constant frame rate";
constexpr char kFloatError[] = "omode pp0 to pp3 needs integer samples";
constexpr char kDclipLengthError[] = "dclip must have as many frames as clip";
constexpr char kStatsError[] = "cannot write the statistics file ";
constexpr char kInterpError[] = "interp must have the format and size of clip";

// variant: 0..3 for pp0..pp3, otherwise -1. False when the text is none of the modes.
inline bool parseOmode(const std::string& text, Settings& s, int& variant) {
  variant = -1;
  if (text.size() == 3 && text[0] == 'p' && text[1] == 'p' && text[2] >= '0' && text[2] <= '3') {
    s.pp = true;
    variant = text[2] - '0';
    return true;
  }
  if (text.size() != 1 || text[0] < '1' || text[0] > '6') return false;
  s.omode = text[0] - '0';
  return true;
}

inline int probeFrame(int i, int frames) { return static_cast<int>(static_cast<int64_t>(frames - 1) * (2 * i + 1) / (2 * kProbes)); }

inline bool sameStats(const FrameStats& a, const FrameStats& b, bool motion) {
  return a.blendMin == b.blendMin && a.blendMax == b.blendMax && a.diffMax == b.diffMax && (!motion || a.motion == b.motion);
}

}  // namespace deblends
