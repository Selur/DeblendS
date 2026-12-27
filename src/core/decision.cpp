// SPDX-License-Identifier: MIT
// Follows srestore 2.7e as published in havsfunc. The comparisons work on products of doubles: their order must stay,
// one borderline case decided differently shifts the cadence of everything after it.
#include "core/decision.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace deblends {

void Decider::shift(double (&history)[kHistory], double value, int size, bool first) {
  for (int i = 0; i + 1 < size; ++i) history[i] = first ? value : history[i + 1];
  history[size - 1] = value;
}

namespace {

// Distance of frame n from the middle of its place in the cadence.
int64_t cadenceOffset(int64_t n, int64_t numr, int64_t denm) { return ((n % denm) * numr * 2 + denm + numr) % (2 * denm) - denm; }

}  // namespace

bool Decider::anchored(int64_t n) const {
  const int64_t cfo = cadenceOffset(n, s_.cadence.numr, s_.cadence.denm);
  return -s_.cadence.numr < cfo && cfo <= s_.cadence.numr;
}

void Decider::push(const FrameStats& stats) {
  const bool first = !filled_;
  filled_ = true;
  ++n_;
  shift(d_, stats.diffMax + kMagicOffset, 8, first);
  shift(m_, !s_.pp && s_.omode == 6 ? stats.motion : 1.0, 8, first);
  double bv = 128.0 - stats.blendMin;
  if (bv < 1.0) bv = 0.125;
  double cv = stats.blendMax - 128.0;
  if (cv < 1.0) cv = 0.125;
  shift(b_, s_.pp ? bv - cv : bv, 7, first);
  shift(c_, cv, 7, first);
}

Decision Decider::step(Position& p, Branches* branches, const bool* repeat) const {
  const int64_t numr = s_.cadence.numr;
  const int64_t denm = s_.cadence.denm;
  const double frfac = s_.cadence.frfac;
  const double thr = thr_;
  const int mode = std::abs(s_.mode);
  const bool pp = s_.pp;
  const int64_t n = n_ - 1;
  double offs = p.offs;
  Branches took;

  const int64_t cfo = cadenceOffset(n, numr, denm);
  const bool bfo = -numr < cfo && cfo <= numr;
  const auto cfoD = static_cast<double>(cfo);
  const auto numrD = static_cast<double>(numr);
  const auto denmD = static_cast<double>(denm);

  if (bfo) {
    if (offs <= -4 * numrD) {
      offs += 2 * denmD;
      took.wrap = 1;
    } else if (offs >= 4 * numrD) {
      offs -= 2 * denmD;
      took.wrap = 2;
    }
  }

  int64_t pos = frfac == 1 ? 0 : bfo ? -roundAway((cfoD + offs) / (2 * numrD)) : p.lpos;
  took.pos = pos;
  double cof = cfoD + offs + 2 * numrD * static_cast<double>(pos);
  p.ldet = (repeat ? *repeat : n + pos == p.ldet) ? -1 : n + pos;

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
  took.turns = roundAway((cof - odm) / (2 * denmD));
  odm += static_cast<double>(took.turns * 2 * denm);
  double odr = blend ? denmD - numrD : clear || highd ? numrD : frfac < 0.5 ? 2 * numrD : 2 * (denmD - numrD);
  odr *= 0.9;

  if (p.ldet >= 0) {
    if (cof > odm + odr) {
      const bool turn = cof - offs - odm - odr > denmD && res;
      took.limit = turn ? 1 : 2;
      cof = turn ? odm + 2 * denmD - odr : odm + odr;
    } else if (cof < odm - odr) {
      const bool turn = offs > denmD && res;
      took.limit = turn ? 3 : 4;
      cof = turn ? odm - 2 * denmD + odr : odm - odr;
    } else if (offs < -1.15 * denmD && res) {
      took.limit = 5;
      cof += 2 * denmD;
    } else if (offs > 1.25 * denmD && res) {
      took.limit = 6;
      cof -= 2 * denmD;
    }
  }

  offs = frfac == 1 ? 0.0 : cof - cfoD - 2 * numrD * static_cast<double>(pos);
  p.offs = offs;
  p.lpos = pos;
  if (branches) *branches = took;
  int64_t opos = frfac == 1 ? 0 : -roundAway((cfoD + offs + (bfo && offs <= -4 * numrD ? denmD : 0.0)) / (2 * numrD));
  pos = std::min<int64_t>(std::max<int64_t>(opos, -2), 2);

  // output frame: resync, duplicates
  const auto j = static_cast<int>(pos + 2);
  dbb = d_[j];
  dbc = d_[j + 1];
  dcn = d_[j + 2];
  dnn = d_[j + 3];

  int dup = 0;
  if (opos == pos && mode >= 2 && mode != 3) {
    const bool there = pos == p.lpos;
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

// ---------------------------------------------------------------------------------------------------------------------

namespace {

// Positions offs = low..high with the same lpos and ldet.
struct Span {
  double low;
  double high;
  int64_t lpos;
  int64_t ldet;
};

// Moves the positions of a span one frame on; cut where the ends take different branches.
void advance(const Decider& d, const Span& span, const bool* repeat, std::vector<Span>& out) {
  Position a{span.low, span.lpos, span.ldet}, b{span.high, span.lpos, span.ldet};
  Branches ba, bb;
  d.step(a, &ba, repeat);
  d.step(b, &bb, repeat);
  if (ba == bb && a.ldet == b.ldet) {
    out.push_back({std::min(a.offs, b.offs), std::max(a.offs, b.offs), a.lpos, a.ldet});
    return;
  }
  if (std::nextafter(span.low, span.high) < span.high) {
    const double middle = span.low + (span.high - span.low) / 2;
    advance(d, {span.low, middle, span.lpos, span.ldet}, repeat, out);
    advance(d, {std::nextafter(middle, span.high), span.high, span.lpos, span.ldet}, repeat, out);
    return;
  }
  out.push_back({a.offs, a.offs, a.lpos, a.ldet});
  out.push_back({b.offs, b.offs, b.lpos, b.ldet});
}

// Joins spans that touch.
void join(std::vector<Span>& spans) {
  std::sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) {
    return a.lpos != b.lpos ? a.lpos < b.lpos : a.ldet != b.ldet ? a.ldet < b.ldet : a.low < b.low;
  });
  size_t kept = 0;
  for (const Span& s : spans) {
    if (kept && spans[kept - 1].lpos == s.lpos && spans[kept - 1].ldet == s.ldet && s.low <= spans[kept - 1].high) {
      spans[kept - 1].high = std::max(spans[kept - 1].high, s.high);
    } else {
      spans[kept++] = s;
    }
  }
  spans.resize(kept);
}

}  // namespace

Timeline::Timeline(const Settings& settings, int frames)
    : s_(settings),
      frames_(frames),
      cadence_(settings.cadence.frfac != 1),
      stats_(static_cast<size_t>(frames)),
      have_(static_cast<size_t>(frames)),
      decisions_(static_cast<size_t>(frames)),
      decided_(static_cast<size_t>(frames)) {
  runs_.emplace(0, Decider(settings));
}

void Timeline::store(int n, const FrameStats& stats) {
  const auto i = static_cast<size_t>(n);
  if (have_[i]) return;
  stats_[i] = stats;
  have_[i] = 1;
  ++stored_;
}

void Timeline::record(int n, const Decision& d) {
  decisions_[static_cast<size_t>(n)] = d;
  decided_[static_cast<size_t>(n)] = 1;
}

// The first missing statistics within from..to, as a block.
bool Timeline::lacking(int from, int to, int& first, int& last) const {
  first = from;
  while (first <= to && has(first)) ++first;
  if (first > to) return false;
  last = std::min(to, first + kBlock - 1);
  return true;
}

// Runs from..to-1 with every possible position; the decider that goes on with frame `to` when a single one is left.
bool Timeline::meet(int from, int to, std::unique_ptr<Decider>& decider) const {
  Decider d(s_, from - Decider::kHistory);
  for (int n = from - Decider::kHistory; n < from; ++n) d.push(stats_[static_cast<size_t>(n)]);
  // offs is turned back by 2 denm beyond 4 numr, so it stays far within this range
  const double reach = 16.0 * static_cast<double>(s_.cadence.denm);
  std::vector<Span> spans{{-reach, reach, 0, 0}}, moved;
  for (int n = from; n < to; ++n) {
    d.push(stats_[static_cast<size_t>(n)]);
    moved.clear();
    if (n == from) {
      // whether the frame before had detected the same one is unknown as well
      const bool yes = true, no = false;
      advance(d, spans[0], &yes, moved);
      advance(d, spans[0], &no, moved);
    } else {
      for (const Span& s : spans) advance(d, s, nullptr, moved);
    }
    join(moved);
    spans.swap(moved);
    if (spans.size() == 1 && spans[0].low == spans[0].high) {
      d.setPosition({spans[0].low, spans[0].lpos, spans[0].ldet});
      decider = std::make_unique<Decider>(d);
      return true;
    }
  }
  return false;
}

// Makes the decision of frame n known.
bool Timeline::decide(int n, int& first, int& last) {
  if (decided_[static_cast<size_t>(n)]) return true;
  if (!cadence_) {
    const int from = std::max(0, n - Decider::kHistory);
    if (lacking(from, n, first, last)) return false;
    Decider d(s_, from);
    for (int k = from; k < n; ++k) d.next(stats_[static_cast<size_t>(k)]);
    record(n, d.next(stats_[static_cast<size_t>(n)]));
    return true;
  }

  auto run = std::prev(runs_.upper_bound(n));
  if (n - run->first > kNear && missing()) {
    for (int length = failedFor_ == n ? failedLength_ * 2 : kFirstRunUp; length <= kLastRunUp; length *= 2) {
      const Decider& any = run->second;
      int from = n - length;
      while (from > run->first && !any.anchored(from)) --from;
      if (from - Decider::kHistory <= run->first) break;  // continuing the run before is shorter
      if (lacking(from - Decider::kHistory, n - 1, first, last)) return false;
      std::unique_ptr<Decider> d;
      if (meet(from, n, d)) {
        run = runs_.emplace(static_cast<int>(d->frame()), *d).first;
        break;
      }
      failedFor_ = n;
      failedLength_ = length;
    }
  }

  if (lacking(run->first, std::min(n + kAhead, frames_ - 1), first, last) && first <= n) return false;
  Decider d = run->second;
  runs_.erase(run);
  for (auto k = static_cast<int>(d.frame()); k <= n; ++k) record(k, d.next(stats_[static_cast<size_t>(k)]));
  runs_.insert_or_assign(n + 1, d);
  return true;
}

bool Timeline::resolve(int n, Choice& choice, int& first, int& last) {
  if (!decide(n, first, last)) return false;
  const Decision& d = decisions_[static_cast<size_t>(n)];
  const int target = std::max(0, std::min(d.target, frames_ - 1));
  if (!decide(target, first, last)) return false;
  choice = {target, d.merge, decisions_[static_cast<size_t>(target)].blend, d.rebuild};
  return true;
}

}  // namespace deblends
