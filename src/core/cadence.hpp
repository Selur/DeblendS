// SPDX-License-Identifier: MIT
// Rate ratio of the cadence detection and the decimation that follows from it.
#pragma once

#include <cstdint>
#include <vector>

namespace deblends {

// Rounds half away from zero.
int64_t roundAway(double x);

struct Cadence {
  double frfac = 1.0;  // target rate / source rate, 1 = no decimation
  int64_t numr = 1;
  int64_t denm = 1;
  bool decimates() const { return numr != denm; }
};

// The nearest common rate below the source rate, the source rate itself if there is none.
double nearestLowerRate(double source);

// resolve = false (omode 1-5 and pp modes): the ratio stays 1. A target above the source rate or below a fifth of it
// passes the clip through as well.
Cadence cadence(double source, double target, bool resolve);

struct Decimation {
  int64_t fpsNum = 0;
  int64_t fpsDen = 1;
  int frames = 0;
  int64_t numr = 1;
  int64_t denm = 1;
  double factor = 1.0;
  int inputFrames = 0;
  // Input frame shown as output frame n.
  int source(int n) const;
};

Decimation decimation(const Cadence& c, int64_t fpsNum, int64_t fpsDen, int frames);

}  // namespace deblends
