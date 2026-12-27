// SPDX-License-Identifier: MIT
// Follows srestore 2.7e as published in havsfunc. The comparisons work on products of doubles: their order must stay,
// one borderline case decided differently shifts the cadence of everything after it.
#include "core/decision.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace deblends {

Decider::Decider(const Settings& settings) : s_(settings), thr_(std::fabs(settings.thresh) + 0.01) {}

void Decider::shift(double (&history)[kHistory], double value, int size, bool first) {
  for (int i = 0; i + 1 < size; ++i) history[i] = first ? value : history[i + 1];
  history[size - 1] = value;
}

Decision Decider::next(const FrameStats& stats) {
  const int64_t numr = s_.cadence.numr;
  const int64_t denm = s_.cadence.denm;
  const double frfac = s_.cadence.frfac;
  const double thr = thr_;
  const int mode = std::abs(s_.mode);
  const bool pp = s_.pp;
  const int64_t n = n_++;
  const bool first = n == 0;

  const int64_t cfo = ((n % denm) * numr * 2 + denm + numr) % (2 * denm) - denm;
  const bool bfo = -numr < cfo && cfo <= numr;
  const auto cfoD = static_cast<double>(cfo);
  const auto numrD = static_cast<double>(numr);
  const auto denmD = static_cast<double>(denm);

  if (bfo) {
    if (offs_ <= -4 * numrD) {
      offs_ += 2 * denmD;
    } else if (offs_ >= 4 * numrD) {
      offs_ -= 2 * denmD;
    }
  }

  int64_t pos = frfac == 1 ? 0 : bfo ? -roundAway((cfoD + offs_) / (2 * numrD)) : lpos_;
  double cof = cfoD + offs_ + 2 * numrD * static_cast<double>(pos);
  ldet_ = n + pos == ldet_ ? -1 : n + pos;

  // histories
  shift(d_, stats.diffMax + kMagicOffset, 8, first);
  shift(m_, !pp && s_.omode == 6 ? stats.motion : 1.0, 8, first);
  double bv = 128.0 - stats.blendMin;
  if (bv < 1.0) bv = 0.125;
  double cv = stats.blendMax - 128.0;
  if (cv < 1.0) cv = 0.125;
  shift(b_, pp ? bv - cv : bv, 7, first);
  shift(c_, cv, 7, first);

  const double d43 = d_[0], d32 = d_[1], d21 = d_[2], d10 = d_[3], d01 = d_[4], d12 = d_[5], d23 = d_[6], d34 = d_[7];
  const double bp3 = b_[0], bp2 = b_[1], bp1 = b_[2], bn0 = b_[3], bn1 = b_[4], bn2 = b_[5];
  const double cp2 = c_[1], cp1 = c_[2], cn0 = c_[3], cn1 = c_[4], cn2 = c_[5];

  // values around the detected position
  const auto i = static_cast<int>(std::min<int64_t>(std::max<int64_t>(pos + 2, 0), 4));
  const double bb = b_[i], bc = b_[i + 1], bn = b_[i + 2];
  const double cb = c_[i], cc = c_[i + 1], cn = c_[i + 2];
  double dbb = d_[i], dbc = d_[i + 1], dcn = d_[i + 2], dnn = d_[i + 3];
  const double dn2 = d_[std::min(i + 4, 7)];
  const double mb1 = m_[i], mb = m_[i + 1], mc = m_[i + 2], mn = m_[i + 3];
  const double mn1 = i < 4 ? m_[i + 4] : 0.01;

  const bool bbool = 0.8 * bc * cb > bb * cc && 0.8 * bc * cn > bn * cc && bc * bc > cc;

  const bool blend = bbool && bc * 5 > cc && dbc + dcn > 1.5 * thr && (dbb < 7 * dbc || dbb < 8 * dcn) &&
                     (dnn < 8 * dcn || dnn < 7 * dbc) &&
                     ((mb < mb1 && mb < mc) || (mn < mn1 && mn < mc) || (dbb + dnn) * 4 < dbc + dcn ||
                      ((bb * cc * 5 < bc * cb || mb > thr) && (bn * cc * 5 < bc * cn || mn > thr) && bc > thr));

  const bool clear = dbb + dbc > thr && dcn + dnn > thr && (bc < 2 * bb || bc < 2 * bn) && (dbb + dnn) * 2 > dbc + dcn &&
                     ((mc < 0.96 * mb && mc < 0.96 * mn && (bb * 2 > cb || bn * 2 > cn) && cc > cb && cc > cn) ||
                      (frfac > 0.45 && frfac < 0.55 && 0.8 * mc > mb1 && 0.8 * mc > mn1 && mb > 0.8 * mn && mn > 0.8 * mb));

  const bool highd = dcn > 5 * dbc && dcn > 5 * dnn && dcn > thr && dbc < thr && dnn < thr;

  const bool lowd = dcn * 5 < dbc && dcn * 5 < dnn && dbc > thr && dnn > thr && dcn < thr && frfac > 0.35 &&
                    (frfac < 0.51 || dcn * 5 < dbb);

  const bool res = (d32 < thr && d21 < thr && d10 < thr && d01 < thr && d12 < thr && d23 < thr && d34 < thr && d43 < thr) ||
                   (dbc * 4 < dbb && dcn * 4 < dbb && dnn * 4 < dbb && dn2 * 4 < dbb) ||
                   (dcn * 4 < dbc && dnn * 4 < dbc && dn2 * 4 < dbc);

  // offset
  double odm = blend ? denmD : clear ? 0.0 : highd ? denmD - numrD : lowd ? 2 * denmD - numrD : cof;
  odm += static_cast<double>(roundAway((cof - odm) / (2 * denmD)) * 2 * denm);
  double odr = blend ? denmD - numrD : clear || highd ? numrD : frfac < 0.5 ? 2 * numrD : 2 * (denmD - numrD);
  odr *= 0.9;

  if (ldet_ >= 0) {
    if (cof > odm + odr) {
      cof = cof - offs_ - odm - odr > denmD && res ? odm + 2 * denmD - odr : odm + odr;
    } else if (cof < odm - odr) {
      cof = offs_ > denmD && res ? odm - 2 * denmD + odr : odm - odr;
    } else if (offs_ < -1.15 * denmD && res) {
      cof += 2 * denmD;
    } else if (offs_ > 1.25 * denmD && res) {
      cof -= 2 * denmD;
    }
  }

  offs_ = frfac == 1 ? 0.0 : cof - cfoD - 2 * numrD * static_cast<double>(pos);
  lpos_ = pos;
  int64_t opos = frfac == 1 ? 0 : -roundAway((cfoD + offs_ + (bfo && offs_ <= -4 * numrD ? denmD : 0.0)) / (2 * numrD));
  pos = std::min<int64_t>(std::max<int64_t>(opos, -2), 2);

  // output frame: resync, duplicates
  const auto j = static_cast<int>(pos + 2);
  dbb = d_[j];
  dbc = d_[j + 1];
  dcn = d_[j + 2];
  dnn = d_[j + 3];

  int dup = 0;
  if (opos == pos && mode >= 2 && mode != 3) {
    const bool there = pos == lpos_;
    if ((dcn * 5 < dbc && dnn * 5 < dbc && (dcn < 1.25 * thr || (bn < bc && there))) ||
        ((dcn * dcn < dbc || dcn * 5 < dbc) && bn < bc && there && dnn < 0.9 * dbc) || (dnn * 9 < dbc && dcn * 3 < dbc)) {
      dup = 1;
    } else if (((dbc * dbc < dcn || dbc * 5 < dcn) && bb < bc && there && dbb < 0.9 * dcn) || (dbb * 9 < dcn && dbc * 3 < dcn) ||
               (dbb * 5 < dcn && dbc * 5 < dcn && (dbc < 1.25 * thr || (bb < bc && there)))) {
      dup = -1;
    }
  }

  const bool mer = !pp && opos == pos && dup == 0 && mode > 2 &&
                   (dbc * 8 < dcn || dbc * 8 < dbb || dcn * 8 < dbc || dcn * 8 < dnn || dbc * 2 < thr || dcn * 2 < thr ||
                    (dnn * 9 < dbc && dcn * 3 < dbc) || (dbb * 9 < dcn && dbc * 3 < dcn));

  // blend replacement, double blend removal, rebuilding
  const double more = 1 + thr * 0.01;
  const bool add = bp1 * cn2 > bn2 * cp1 * more && bn0 * cn2 > bn2 * cn0 * more && cn2 * bn1 > cn1 * bn2 * more;
  bool rebuild = false;
  if (pp) {
    dup = 0;
    if (bn0 > bp2 && bn0 >= bp1 && bn0 > bn1 && bn0 > bn2 && cn0 < 125) {
      if (d12 * d12 < d10 || d12 * 9 < d10) {
        dup = 1;
      } else if (!(d10 * d10 < d12 || d10 * 9 < d12)) {
        rebuild = true;  // neither neighbour is clean
      }
    } else if (bp1 > bp3 && bp1 >= bp2 && bp1 > bn0 && bp1 > bn1) {
      dup = 1;
    }
  } else if (dup == 0 && s_.omode < 5) {
    if (bbool) {
      const bool previous = (s_.omode == 4 && bp1 * cn1 < bn1 * cp1) || (s_.omode == 3 && d10 < d01) || s_.omode == 1;
      dup = previous ? -1 : 1;
    }
  } else if (dup == 0 && s_.omode == 5) {
    if (bp1 * cp2 > bp2 * cp1 * more && bn0 * cp2 > bp2 * cn0 * more && cp2 * bn1 > cn1 * bp2 * more &&
        (!add || cp2 * bn2 > cn2 * bp2)) {
      dup = -2;
    } else if (add) {
      dup = 2;
    } else if (bn0 * cp1 > bp1 * cn0 && (bn0 * cn1 < bn1 * cn0 || cp1 * bn1 > cn1 * bp1)) {
      dup = -1;
    } else if (bn0 * cn1 > bn1 * cn0) {
      dup = 1;
    }
  }

  Decision out;
  out.blend = blend;
  out.rebuild = rebuild;
  if (rebuild) {
    out.target = static_cast<int>(n);
    return out;
  }
  out.merge = mer && dup == 0;
  out.target = static_cast<int>(n + opos + dup - (out.merge && dbc < dcn ? 1 : 0));
  return out;
}

bool Timeline::resolve(int n, Choice& choice) const {
  if (n >= known()) return false;
  const Decision& d = decisions_[static_cast<size_t>(n)];
  const int target = std::max(0, std::min(d.target, frames_ - 1));
  if (target >= known()) return false;
  choice = {target, d.merge, decisions_[static_cast<size_t>(target)].blend, d.rebuild};
  return true;
}

}  // namespace deblends
