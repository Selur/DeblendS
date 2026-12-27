// SPDX-License-Identifier: MIT
#include "core/cadence.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numeric>

namespace deblends {

namespace {

int64_t roundEven(double x) {
  const double below = std::floor(x);
  const double rest = x - below;
  const auto i = static_cast<int64_t>(below);
  if (rest > 0.5 || (rest == 0.5 && (i & 1))) return i + 1;
  return i;
}

}  // namespace

int64_t roundAway(double x) {
  return static_cast<int64_t>(x > 0 ? std::floor(x + 0.5) : std::ceil(x - 0.5));
}

double nearestLowerRate(double source) {
  static const double rates[] = {24000.0 / 1001, 24.0, 25.0, 30000.0 / 1001, 30.0, 48000.0 / 1001, 48.0, 50.0, 60000.0 / 1001, 60.0};
  double best = source;
  bool found = false;
  for (const double rate : rates) {
    if (rate < source - 0.01 && (!found || rate > best)) {
      best = rate;
      found = true;
    }
  }
  return best;
}

Cadence cadence(double source, double target, bool resolve) {
  Cadence c;
  if (resolve && !(target * 5 < source || target > source)) c.frfac = std::fabs(target) / source;

  if (std::fabs(c.frfac * 1001 - static_cast<double>(roundAway(c.frfac * 1001))) < 0.01) {
    c.numr = roundAway(c.frfac * 1001);
  } else if (std::fabs(1001 / c.frfac - static_cast<double>(roundAway(1001 / c.frfac))) < 0.01) {
    c.numr = 1001;
  } else {
    c.numr = roundAway(c.frfac * 9000);
  }

  // hundredths of a frame, when that comes closer to the wanted rate
  const auto numr = static_cast<double>(c.numr);
  const double byRatio = std::fabs(source * numr / static_cast<double>(roundAway(numr / c.frfac)) - target);
  const double byHundredths =
      std::fabs(source * static_cast<double>(roundAway(target * 100)) / static_cast<double>(roundAway(source * 100)) - target);
  if (byRatio > byHundredths) c.numr = roundAway(target * 100);
  c.denm = roundAway(static_cast<double>(c.numr) / c.frfac);
  return c;
}

int Decimation::source(int n) const {
  if (frames == inputFrames && factor == 1.0) return n;
  // down, like ChangeFPS of AviSynth: the cadence only works out a position for these frames
  return static_cast<int>(std::min<int64_t>(static_cast<int64_t>(n) * denm / numr, inputFrames - 1));
}

Decimation decimation(const Cadence& c, int64_t fpsNum, int64_t fpsDen, int frames) {
  Decimation d;
  d.inputFrames = frames;
  d.frames = frames;
  d.fpsNum = fpsNum;
  d.fpsDen = fpsDen;
  if (!c.decimates()) return d;
  d.numr = c.numr;
  d.denm = c.denm;
  d.fpsNum = fpsNum * c.numr;
  d.fpsDen = fpsDen * c.denm;
  const int64_t g = std::gcd(d.fpsNum, d.fpsDen);
  d.fpsNum /= g;
  d.fpsDen /= g;
  d.factor = (static_cast<double>(d.fpsNum) / static_cast<double>(d.fpsDen)) * (static_cast<double>(fpsDen) / static_cast<double>(fpsNum));
  d.frames = static_cast<int>(roundEven(frames * d.factor));
  return d;
}

}  // namespace deblends
