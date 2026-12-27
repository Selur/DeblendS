// SPDX-License-Identifier: MIT
// Every row kernel of every available instruction set against the plain C++ version, on random and extreme samples and
// for all widths up to a few vectors. Prints the instruction sets it has tested.
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include "core/kernels.hpp"

using namespace deblends;

namespace {

constexpr int kMaxWidth = 200;
constexpr int kRounds = 12;
int failures = 0;

template <typename T>
struct Data {
  std::vector<T> rows[4];
  std::vector<float> squares[2];

  Data(std::mt19937& rng, int peak, int round) {
    for (auto& r : rows) {
      r.resize(kMaxWidth + 2);
      for (T& v : r) {
        const auto x = static_cast<int>(rng() % static_cast<unsigned>(peak + 1));
        // plain noise, then small steps around the middle, then only the extremes
        v = static_cast<T>(round % 3 == 0 ? x : round % 3 == 1 ? (peak + 1) / 2 - 3 + x % 7 : x % 2 ? peak : 0);
      }
    }
    for (auto& s : squares) {
      s.resize(kMaxWidth);
      for (float& v : s) {
        const auto x = static_cast<float>(rng() % (round % 2 ? 4U : static_cast<unsigned>(peak / 2 + 1)));
        v = x * x;
      }
    }
  }
};

template <typename T, typename Run>
void compare(const char* set, const char* name, int bits, int width, Run run, const RowKernels<T>& expected, const RowKernels<T>& got) {
  // guard values behind the row show writes beyond its end
  std::vector<T> a(kMaxWidth + 64, T{77}), b(kMaxWidth + 64, T{77});
  run(expected, a.data());
  run(got, b.data());
  if (a != b) {
    if (failures++ < 20) std::printf("FAIL %s %s %d bit width %d\n", set, name, bits, width);
  }
}

template <typename T>
void test(const char* set, const RowKernels<T>& c, const RowKernels<T>& k, int bits) {
  std::mt19937 rng(static_cast<unsigned>(bits));
  const int peak = (1 << bits) - 1, half = 1 << (bits - 1);
  for (int round = 0; round < kRounds; ++round) {
    const Data<T> d(rng, peak, round);
    const T* r[4];
    for (int i = 0; i < 4; ++i) r[i] = d.rows[i].data() + 1;
    for (int w = 1; w <= kMaxWidth; ++w) {
      const auto check = [&](const char* name, auto run) { compare<T>(set, name, bits, w, run, c, k); };
      std::vector<int32_t> columns(kMaxWidth + 2);
      std::vector<T> narrow(kMaxWidth + 2);
      using K = RowKernels<T>;
      check("box", [&](const K& f, T* o) { f.box(r[0], r[1], r[2], o, columns.data(), w); });
      check("gauss", [&](const K& f, T* o) { f.gauss(r[0], r[1], r[2], o, columns.data(), w); });
      check("maximum", [&](const K& f, T* o) { f.maximum(r[0], r[1], r[2], o, narrow.data(), w); });
      check("extrapolate", [&](const K& f, T* o) { f.extrapolate(r[0], r[1], o, peak, w); });
      check("difference", [&](const K& f, T* o) { f.difference(r[0], r[1], o, half, peak, w); });
      check("share", [&](const K& f, T* o) { f.share(d.squares[0].data(), d.squares[1].data(), o, peak, w); });
      check("differenceMask", [&](const K& f, T* o) { f.differenceMask(r[0], r[1], o, bits, w); });
      check("decide", [&](const K& f, T* o) {
        std::memcpy(o, r[0], static_cast<size_t>(w) * sizeof(T));
        f.decide(r[1], o, peak, w);
      });
      check("masked", [&](const K& f, T* o) { f.masked(r[0], r[1], r[2], o, bits, w); });
      check("around", [&](const K& f, T* o) { f.around(r[0], r[1], r[2], r[3], o, peak, w); });
      check("merge", [&](const K& f, T* o) { f.merge(r[0], r[1], o, w); });
      check("clip", [&](const K& f, T* o) { f.clip(r[0], r[1], r[2], o, w); });
      check("blur", [&](const K& f, T* o) { f.blur(r[0], r[1], r[2], o, w); });

      std::vector<float> fa(kMaxWidth + 64, 1.0F), fb = fa;
      c.squares(r[0], r[1], fa.data(), half, peak, w);
      k.squares(r[0], r[1], fb.data(), half, peak, w);
      std::vector<int32_t> sa(kMaxWidth + 64, 5), sb = sa;
      c.weigh(r[0], sa.data(), 7, bits == 8 ? 8 : 0, w);
      k.weigh(r[0], sb.data(), 7, bits == 8 ? 8 : 0, w);
      if (fa != fb || sa != sb) {
        if (failures++ < 20) std::printf("FAIL %s %s %d bit width %d\n", set, fa != fb ? "squares" : "weigh", bits, w);
      }
    }
  }
}

}  // namespace

int main() {
  const Kernels* c = selectKernels(0);
  for (int opt = 1; opt <= 5; ++opt) {
    const Kernels* k = selectKernels(opt);
    if (!k) continue;
    const int before = failures;
    test<uint8_t>(k->name, c->u8, k->u8, 8);
    for (const int bits : {10, 12, 16}) test<uint16_t>(k->name, c->u16, k->u16, bits);
    std::printf("%s %s\n", failures == before ? "ok  " : "FAIL", k->name);
  }
  std::printf("automatic: %s\n", selectKernels(-1)->name);
  return failures ? 1 : 0;
}
