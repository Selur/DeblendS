// SPDX-License-Identifier: MIT
#include <arm_neon.h>

#include "core/kernels_impl.hpp"

namespace deblends {
namespace {

template <typename T>
struct NeonNative;

template <>
struct NeonNative<uint8_t> {
  static constexpr int kLanes = 16;
  using R = uint8x16_t;
  static R load(const uint8_t* p) { return vld1q_u8(p); }
  static void store(uint8_t* p, R v) { vst1q_u8(p, v); }
  static R low(R a, R b) { return vminq_u8(a, b); }
  static R high(R a, R b) { return vmaxq_u8(a, b); }
  static R mean(R a, R b) { return vrhaddq_u8(a, b); }
};

template <>
struct NeonNative<uint16_t> {
  static constexpr int kLanes = 8;
  using R = uint16x8_t;
  static R load(const uint16_t* p) { return vld1q_u16(p); }
  static void store(uint16_t* p, R v) { vst1q_u16(p, v); }
  static R low(R a, R b) { return vminq_u16(a, b); }
  static R high(R a, R b) { return vmaxq_u16(a, b); }
  static R mean(R a, R b) { return vrhaddq_u16(a, b); }
};

struct Neon {
  static constexpr int kLanes = 4;
  using I = int32x4_t;
  using F = float32x4_t;
  template <typename T>
  using Native = NeonNative<T>;
  static uint32x4_t u(I v) { return vreinterpretq_u32_s32(v); }
  static I s(uint32x4_t v) { return vreinterpretq_s32_u32(v); }
  static I set(int32_t v) { return vdupq_n_s32(v); }
  static I load(const uint8_t* p) {
    const uint32_t four = static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
    return s(vmovl_u16(vget_low_u16(vmovl_u8(vcreate_u8(four)))));
  }
  static I load(const uint16_t* p) { return s(vmovl_u16(vld1_u16(p))); }
  static I load(const int32_t* p) { return vld1q_s32(p); }
  static void store(uint16_t* p, I v) { vst1_u16(p, vmovn_u32(u(v))); }
  static void store(uint8_t* p, I v) {
    const uint16x4_t half = vmovn_u32(u(v));
    const uint32_t four = vget_lane_u32(vreinterpret_u32_u8(vmovn_u16(vcombine_u16(half, half))), 0);
    p[0] = static_cast<uint8_t>(four);
    p[1] = static_cast<uint8_t>(four >> 8);
    p[2] = static_cast<uint8_t>(four >> 16);
    p[3] = static_cast<uint8_t>(four >> 24);
  }
  static void store(int32_t* p, I v) { vst1q_s32(p, v); }
  static I add(I a, I b) { return vaddq_s32(a, b); }
  static I sub(I a, I b) { return vsubq_s32(a, b); }
  static I mul(I a, I b) { return vmulq_s32(a, b); }
  static I low(I a, I b) { return vminq_s32(a, b); }
  static I high(I a, I b) { return vmaxq_s32(a, b); }
  template <int N>
  static I left(I a) { return vshlq_n_s32(a, N); }
  template <int N>
  static I right(I a) { return vshrq_n_s32(a, N); }
  static I rightBits(I a, int n) { return s(vshlq_u32(u(a), vdupq_n_s32(-n))); }
  static I leftBits(I a, int n) { return vshlq_s32(a, vdupq_n_s32(n)); }
  static I greater(I a, I b) { return s(vcgtq_s32(a, b)); }
  static I equal(I a, I b) { return s(vceqq_s32(a, b)); }
  static I both(I a, I b) { return vandq_s32(a, b); }
  static I either(I a, I b) { return vorrq_s32(a, b); }
  static I pick(I mask, I a, I b) { return vbslq_s32(u(mask), a, b); }
  static F setF(float v) { return vdupq_n_f32(v); }
  static F loadF(const float* p) { return vld1q_f32(p); }
  static void storeF(float* p, F v) { vst1q_f32(p, v); }
  static F toF(I v) { return vcvtq_f32_s32(v); }
  static I nearest(F v) { return vcvtnq_s32_f32(v); }
  static F addF(F a, F b) { return vaddq_f32(a, b); }
  static F mulF(F a, F b) { return vmulq_f32(a, b); }
  static F divF(F a, F b) { return vdivq_f32(a, b); }
  static F lowF(F a, F b) { return vminq_f32(a, b); }
  static F highF(F a, F b) { return vmaxq_f32(a, b); }
};

}  // namespace

extern const Kernels kKernelsNeon;
constexpr Kernels kTable = makeKernels<Neon>("NEON");
const Kernels kKernelsNeon = kTable;
}  // namespace deblends
