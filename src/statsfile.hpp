// SPDX-License-Identifier: MIT
// File with the statistics of a whole clip, so that a second pass, a preview or parts of an encode need no new scan.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/decision.hpp"

namespace deblends {

// Everything the statistics depend on, apart from the pictures themselves.
struct StatsKey {
  int32_t frames = 0;
  int32_t width = 0;
  int32_t height = 0;
  int32_t format = 0;  // of the detection clip
  int32_t bsize = 0;
  int32_t chroma = 0;
  int32_t pp = 0;
  int32_t denoise = 0;
};

// False when the file is missing, damaged or made with other settings.
bool readStats(const std::string& path, const StatsKey& key, std::vector<FrameStats>& stats);
#if defined(_WIN32)
// The path as wide text: UTF-8 as VapourSynth gives it, else in the code page, as a script of AviSynth+ may be written.
// Throws when it is neither.
std::wstring widePath(const std::string& path, unsigned codePage);
#endif

// False when no file can be created next to path.
bool canWriteStats(const std::string& path);
// Written under a temporary name first, so that a reader never sees half a file.
bool writeStats(const std::string& path, const StatsKey& key, const std::vector<FrameStats>& stats);

}  // namespace deblends
