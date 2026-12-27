// SPDX-License-Identifier: MIT
// The row loops over the operations V of an instruction set. Included once by every kernels_*.cpp.
// Everything here has internal linkage and nothing from the standard library is used: these files are compiled for
// different processors, and a shared inline function could end up in the program in the version of the newest one.
#pragma once

#include "core/kernels.hpp"

namespace deblends {
namespace {

// One value at a time, for the ends of the rows.
struct Scalar {
  static constexpr int kLanes = 1;
  using I = int32_t;
  using F = float;
  static I set(int32_t v) { return v; }
  static I load(const uint8_t* p) { return *p; }
  static I load(const uint16_t* p) { return *p; }
  static I load(const int32_t* p) { return *p; }
  static void store(uint8_t* p, I v) { *p = static_cast<uint8_t>(v); }
  static void store(uint16_t* p, I v) { *p = static_cast<uint16_t>(v); }
  static void store(int32_t* p, I v) { *p = v; }
  static I add(I a, I b) { return static_cast<I>(static_cast<uint32_t>(a) + static_cast<uint32_t>(b)); }
  static I sub(I a, I b) { return a - b; }
  static I mul(I a, I b) { return static_cast<I>(static_cast<uint32_t>(a) * static_cast<uint32_t>(b)); }  // factors 0..65535
  static I low(I a, I b) { return a < b ? a : b; }
  static I high(I a, I b) { return a > b ? a : b; }
  template <int N>
  static I left(I a) { return static_cast<I>(static_cast<uint32_t>(a) << N); }
  template <int N>
  static I right(I a) { return a >> N; }  // keeps the sign
  static I rightBits(I a, int n) { return static_cast<I>(static_cast<uint32_t>(a) >> n); }  // unsigned
  static I leftBits(I a, int n) { return static_cast<I>(static_cast<uint32_t>(a) << n); }
  static I greater(I a, I b) { return a > b ? -1 : 0; }
  static I equal(I a, I b) { return a == b ? -1 : 0; }
  static I both(I a, I b) { return a & b; }
  static I either(I a, I b) { return a | b; }
  static I pick(I mask, I a, I b) { return mask ? a : b; }
  static F setF(float v) { return v; }
  static F loadF(const float* p) { return *p; }
  static void storeF(float* p, F v) { *p = v; }
  static F toF(I v) { return static_cast<float>(v); }
  static I nearest(F v) {  // ties to even, 0 <= v < 2^22
    volatile float shifted = v + 8388608.0F;
    return static_cast<int32_t>(shifted - 8388608.0F);
  }
  static F addF(F a, F b) { return a + b; }
  static F mulF(F a, F b) { return a * b; }
  static F divF(F a, F b) { return a / b; }
  static F lowF(F a, F b) { return a < b ? a : b; }
  static F highF(F a, F b) { return a > b ? a : b; }

  // samples in their own size
  template <typename T>
  struct Native {
    static constexpr int kLanes = 1;
    using R = T;
    static R load(const T* p) { return *p; }
    static void store(T* p, R v) { *p = v; }
    static R low(R a, R b) { return a < b ? a : b; }
    static R high(R a, R b) { return a > b ? a : b; }
    static R mean(R a, R b) { return static_cast<T>((a + b + 1) >> 1); }
  };
};

template <typename O>
typename O::I limit(typename O::I v, typename O::I peak) {
  return O::low(O::high(v, O::set(0)), peak);
}

// v / 2^N, ties to even, v >= 0
template <typename O, int N>
typename O::I shiftEven(typename O::I v) {
  const auto odd = O::both(O::template right<N>(v), O::set(1));
  return O::template right<N>(O::add(O::add(v, O::set((1 << (N - 1)) - 1)), odd));
}

// Calls step(V, x) for whole vectors and step(Scalar, x) for the rest.
template <typename V, typename Step>
void each(int width, Step step) {
  int x = 0;
  for (; x + V::kLanes <= width; x += V::kLanes) step(V{}, x);
  for (; x < width; ++x) step(Scalar{}, x);
}
template <typename V, typename T, typename Step>
void eachNative(int width, Step step) {
  using N = typename V::template Native<T>;
  int x = 0;
  for (; x + N::kLanes <= width; x += N::kLanes) step(N{}, x);
  for (; x < width; ++x) step(typename Scalar::template Native<T>{}, x);
}

template <typename V, typename T>
struct Rows {
  static void box(const T* a, const T* b, const T* c, T* o, int32_t* columns, int width) {
    int32_t* k = columns + 1;
    each<V>(width, [=](auto ops, int x) {
      using O = decltype(ops);
      O::store(k + x, O::add(O::add(O::load(a + x), O::load(b + x)), O::load(c + x)));
    });
    k[-1] = k[0];
    k[width] = k[width - 1];
    each<V>(width, [=](auto ops, int x) {
      using O = decltype(ops);
      const auto sum = O::add(O::add(O::load(k + x - 1), O::load(k + x)), O::load(k + x + 1));
      O::store(o + x, shiftEven<O, 3>(O::sub(sum, O::load(b + x))));
    });
  }

  static void gauss(const T* a, const T* b, const T* c, T* o, int32_t* columns, int width) {
    int32_t* k = columns + 1;
    each<V>(width, [=](auto ops, int x) {
      using O = decltype(ops);
      O::store(k + x, O::add(O::add(O::load(a + x), O::template left<1>(O::load(b + x))), O::load(c + x)));
    });
    k[-1] = k[0];
    k[width] = k[width - 1];
    each<V>(width, [=](auto ops, int x) {
      using O = decltype(ops);
      const auto sum = O::add(O::add(O::load(k + x - 1), O::template left<1>(O::load(k + x))), O::load(k + x + 1));
      O::store(o + x, shiftEven<O, 4>(sum));
    });
  }

  static void maximum(const T* a, const T* b, const T* c, T* o, T* columns, int width) {
    T* k = columns + 1;
    eachNative<V, T>(width, [=](auto ops, int x) {
      using N = decltype(ops);
      N::store(k + x, N::high(N::high(N::load(a + x), N::load(b + x)), N::load(c + x)));
    });
    k[-1] = k[0];
    k[width] = k[width - 1];
    eachNative<V, T>(width, [=](auto ops, int x) {
      using N = decltype(ops);
      N::store(o + x, N::high(N::high(N::load(k + x - 1), N::load(k + x)), N::load(k + x + 1)));
    });
  }

  static void extrapolate(const T* a, const T* b, T* o, int32_t peak, int width) {
    each<V>(width, [=](auto ops, int x) {
      using O = decltype(ops);
      O::store(o + x, limit<O>(O::sub(O::template left<1>(O::load(a + x)), O::load(b + x)), O::set(peak)));
    });
  }

  static void difference(const T* a, const T* b, T* o, int32_t half, int32_t peak, int width) {
    each<V>(width, [=](auto ops, int x) {
      using O = decltype(ops);
      O::store(o + x, limit<O>(O::add(O::sub(O::load(a + x), O::load(b + x)), O::set(half)), O::set(peak)));
    });
  }

  static void squares(const T* smooth, const T* p, float* o, int32_t half, int32_t peak, int width) {
    each<V>(width, [=](auto ops, int x) {
      using O = decltype(ops);
      const auto h = O::set(half);
      const auto d = O::toF(O::sub(limit<O>(O::add(O::sub(O::load(smooth + x), O::load(p + x)), h), O::set(peak)), h));
      O::storeF(o + x, O::mulF(d, d));
    });
  }

  // The squares are whole numbers: with an empty sum the numerator is 0 as well.
  static void share(const float* a, const float* b, T* o, int32_t peak, int width) {
    const auto scale = static_cast<float>(peak);
    each<V>(width, [=](auto ops, int x) {
      using O = decltype(ops);
      const auto p = O::loadF(a + x);
      const auto sum = O::highF(O::addF(p, O::loadF(b + x)), O::setF(1.0F));
      O::store(o + x, O::nearest(O::mulF(O::divF(p, sum), O::setF(scale))));
    });
  }

  static void differenceMask(const T* a, const T* b, T* o, int bits, int width) {
    const int32_t peak = (1 << bits) - 1;
    const int32_t small = 4 << (bits - 8);
    const auto gain = static_cast<float>(200 << (bits - 8));
    const auto offset = static_cast<float>(28 << (bits - 8));
    const auto top = static_cast<float>(peak);
    each<V>(width, [=](auto ops, int x) {
      using O = decltype(ops);
      const auto p = O::load(a + x), q = O::load(b + x);
      const auto sum = O::add(p, q);
      const auto share = O::divF(O::toF(p), O::toF(O::high(sum, O::set(1))));
      auto m = O::nearest(O::lowF(O::addF(O::mulF(share, O::setF(gain)), O::setF(offset)), O::setF(top)));
      const auto s = O::set(small);
      m = O::pick(O::both(O::greater(p, O::template left<1>(q)), O::greater(s, q)), O::set(peak), m);
      const auto none = O::both(O::greater(q, O::template left<1>(p)), O::greater(s, p));
      m = O::pick(O::either(none, O::equal(sum, O::set(0))), O::set(0), m);
      O::store(o + x, m);
    });
  }

  static void decide(const T* d, T* o, int32_t peak, int width) {
    each<V>(width, [=](auto ops, int x) {
      using O = decltype(ops);
      const auto top = O::set(peak), zero = O::set(0);
      const auto m = O::load(o + x), v = O::load(d + x);
      const auto undecided = O::both(O::greater(m, zero), O::greater(top, m));
      O::store(o + x, O::pick(O::both(undecided, O::either(O::equal(v, zero), O::equal(v, top))), v, m));
    });
  }

  static void masked(const T* a, const T* b, const T* mask, T* o, int bits, int width) {
    const int32_t peak = (1 << bits) - 1;
    each<V>(width, [=](auto ops, int x) {
      using O = decltype(ops);
      const auto m = O::load(mask + x);
      const auto sum = O::add(O::mul(O::load(a + x), O::sub(O::set(peak), m)), O::mul(O::load(b + x), m));
      const auto v = O::add(sum, O::set(peak / 2 + 1));
      O::store(o + x, O::rightBits(O::add(v, O::rightBits(v, bits)), bits));  // the exact quotient by peak
    });
  }

  static void around(const T* a, const T* b, const T* c, const T* d, T* o, int32_t peak, int width) {
    each<V>(width, [=](auto ops, int x) {
      using O = decltype(ops);
      const auto inner = O::template left<1>(O::add(O::load(b + x), O::load(c + x)));
      const auto v = O::sub(O::sub(inner, O::load(a + x)), O::load(d + x));
      O::store(o + x, shiftEven<O, 1>(limit<O>(v, O::set(2 * peak))));
    });
  }

  static void merge(const T* a, const T* b, T* o, int width) {
    eachNative<V, T>(width, [=](auto ops, int x) {
      using N = decltype(ops);
      N::store(o + x, N::mean(N::load(a + x), N::load(b + x)));
    });
  }

  static void clip(const T* a, const T* b, const T* c, T* o, int width) {
    eachNative<V, T>(width, [=](auto ops, int x) {
      using N = decltype(ops);
      const auto p = N::load(a + x - 1), q = N::load(a + x);
      auto min1 = N::low(p, q), min2 = N::high(p, q);
      auto max1 = min2, max2 = min1;
      const auto take = [&](typename N::R v) {
        min2 = N::low(min2, N::high(min1, v));
        min1 = N::low(min1, v);
        max2 = N::high(max2, N::low(max1, v));
        max1 = N::high(max1, v);
      };
      take(N::load(a + x + 1));
      take(N::load(b + x - 1));
      take(N::load(b + x + 1));
      take(N::load(c + x - 1));
      take(N::load(c + x));
      take(N::load(c + x + 1));
      N::store(o + x, N::low(N::high(N::load(b + x), min2), max2));
    });
  }

  static void blur(const T* a, const T* b, const T* c, T* o, int width) {
    each<V>(width, [=](auto ops, int x) {
      using O = decltype(ops);
      const auto corners = O::add(O::add(O::load(a + x - 1), O::load(a + x + 1)), O::add(O::load(c + x - 1), O::load(c + x + 1)));
      const auto sides = O::add(O::add(O::load(a + x), O::load(c + x)), O::add(O::load(b + x - 1), O::load(b + x + 1)));
      const auto sum = O::add(O::add(corners, O::template left<1>(sides)), O::template left<2>(O::load(b + x)));
      O::store(o + x, O::template right<4>(O::add(sum, O::set(8))));
    });
  }

  static void weigh(const T* p, int32_t* sum, int32_t weight, int extra, int width) {
    each<V>(width, [=](auto ops, int x) {
      using O = decltype(ops);
      O::store(sum + x, O::add(O::load(sum + x), O::mul(O::leftBits(O::load(p + x), extra), O::set(weight))));
    });
  }

  static constexpr RowKernels<T> table() {
    return {box, gauss, maximum, extrapolate, difference, squares, share, differenceMask, decide, masked, around, merge, clip, blur, weigh};
  }
};

template <typename V>
constexpr Kernels makeKernels(const char* name) {
  return {name, Rows<V, uint8_t>::table(), Rows<V, uint16_t>::table()};
}

}  // namespace
}  // namespace deblends
