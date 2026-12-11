#include "fm2k/render.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace fm2k {

namespace {

constexpr uint16_t kRgb555HalfMask = 0x3DEFu;
constexpr uint16_t kRgb555BlurMask = 0x739Cu;

inline uint8_t r5_of(uint16_t c) { return static_cast<uint8_t>((c >> 10) & 0x1Fu); }
inline uint8_t g5_of(uint16_t c) { return static_cast<uint8_t>((c >> 5) & 0x1Fu); }
inline uint8_t b5_of(uint16_t c) { return static_cast<uint8_t>(c & 0x1Fu); }

inline uint16_t blend_pixel_555(uint16_t dst, uint16_t src, BlendMode mode, int32_t alpha_0_32) {
  switch (mode) {
    case BlendMode::Opaque:
      return src;
    case BlendMode::HalfAlpha:
      return static_cast<uint16_t>(((dst >> 1) & kRgb555HalfMask) + ((src >> 1) & kRgb555HalfMask));
    case BlendMode::Additive:
      return pack_rgb555(
          static_cast<uint8_t>(std::min<int32_t>(31, r5_of(dst) + r5_of(src))),
          static_cast<uint8_t>(std::min<int32_t>(31, g5_of(dst) + g5_of(src))),
          static_cast<uint8_t>(std::min<int32_t>(31, b5_of(dst) + b5_of(src))));
    case BlendMode::Subtractive:
      return pack_rgb555(
          static_cast<uint8_t>(std::max<int32_t>(0, r5_of(dst) - r5_of(src))),
          static_cast<uint8_t>(std::max<int32_t>(0, g5_of(dst) - g5_of(src))),
          static_cast<uint8_t>(std::max<int32_t>(0, b5_of(dst) - b5_of(src))));
    case BlendMode::CustomAlpha: {
      const uint32_t a = static_cast<uint32_t>(std::clamp<int32_t>(alpha_0_32, 0, 32));
      const uint32_t inv = 32u - a;
      const uint32_t rb = (((src & 0x7C1Fu) * inv + (dst & 0x7C1Fu) * a) >> 5) & 0x7C1Fu;
      const uint32_t g = (((src & 0x03E0u) * inv + (dst & 0x03E0u) * a) >> 5) & 0x03E0u;
      return static_cast<uint16_t>(rb | g);
    }
  }
  return src;
}

template <BlendMode Mode, bool FlipX>
void blit_subrect_loop(
    uint16_t* __restrict dst_buf,
    const uint8_t* __restrict px,
    const uint16_t* __restrict lut,
    int32_t iw,
    int32_t dst_x,
    int32_t dst_y,
    int32_t src_x0,
    int32_t src_y0,
    int32_t sub_w,
    int32_t sub_h,
    int32_t clip_x0,
    int32_t clip_y0,
    int32_t clip_x1,
    int32_t clip_y1,
    bool flip_y,
    int32_t alpha_0_32) {
  const uint32_t a = static_cast<uint32_t>(std::clamp<int32_t>(alpha_0_32, 0, 32));
  const uint32_t inv = 32u - a;
  const int32_t span = clip_x1 - clip_x0;
  const int32_t start_local_x = clip_x0 - dst_x;
  const bool zero_transparent = (lut[0] == 0);
  bool lut_has_zero = zero_transparent;
  if (!lut_has_zero && Mode == BlendMode::Opaque && !FlipX) {
    for (int k = 1; k < kPaletteColors; ++k) {
      if (lut[k] == 0) {
        lut_has_zero = true;
        break;
      }
    }
  }

  for (int32_t dy = clip_y0; dy < clip_y1; ++dy) {
    const int32_t local_y = dy - dst_y;
    const int32_t sy = src_y0 + (flip_y ? (sub_h - 1 - local_y) : local_y);
    const uint8_t* __restrict src_row = px + static_cast<size_t>(sy) * static_cast<size_t>(iw);
    uint16_t* __restrict dst_row =
        dst_buf + static_cast<size_t>(dy) * static_cast<size_t>(kCanvasWidth) + clip_x0;

    if constexpr (!FlipX) {
      const uint8_t* __restrict s = src_row + src_x0 + start_local_x;
      if constexpr (Mode == BlendMode::Opaque) {
        int32_t i = 0;
        if (!lut_has_zero) {
          for (; i + 8 <= span; i += 8) {
#if defined(__aarch64__)
            const uint64_t lo = static_cast<uint64_t>(lut[s[i + 0]]) |
                                (static_cast<uint64_t>(lut[s[i + 1]]) << 16) |
                                (static_cast<uint64_t>(lut[s[i + 2]]) << 32) |
                                (static_cast<uint64_t>(lut[s[i + 3]]) << 48);
            const uint64_t hi = static_cast<uint64_t>(lut[s[i + 4]]) |
                                (static_cast<uint64_t>(lut[s[i + 5]]) << 16) |
                                (static_cast<uint64_t>(lut[s[i + 6]]) << 32) |
                                (static_cast<uint64_t>(lut[s[i + 7]]) << 48);
            const uint16x8_t src_v = vcombine_u16(vcreate_u16(lo), vcreate_u16(hi));
            vst1q_u16(dst_row + i, src_v);
#else
            for (int k = 0; k < 8; ++k) {
              dst_row[i + k] = lut[s[i + k]];
            }
#endif
          }
        } else if (zero_transparent) {
          for (; i + 8 <= span; i += 8) {
            uint64_t pix8 = 0;
            std::memcpy(&pix8, s + i, 8);
            if (pix8 == 0) {
              continue;
            }
#if defined(__aarch64__)
            const uint64_t lo = static_cast<uint64_t>(lut[s[i + 0]]) |
                                (static_cast<uint64_t>(lut[s[i + 1]]) << 16) |
                                (static_cast<uint64_t>(lut[s[i + 2]]) << 32) |
                                (static_cast<uint64_t>(lut[s[i + 3]]) << 48);
            const uint64_t hi = static_cast<uint64_t>(lut[s[i + 4]]) |
                                (static_cast<uint64_t>(lut[s[i + 5]]) << 16) |
                                (static_cast<uint64_t>(lut[s[i + 6]]) << 32) |
                                (static_cast<uint64_t>(lut[s[i + 7]]) << 48);
            const uint16x8_t src_v = vcombine_u16(vcreate_u16(lo), vcreate_u16(hi));
            const uint16x8_t dst_v = vld1q_u16(dst_row + i);
            vst1q_u16(dst_row + i, vbslq_u16(vceqzq_u16(src_v), dst_v, src_v));
#else
            for (int k = 0; k < 8; ++k) {
              const uint16_t c = lut[s[i + k]];
              if (c) dst_row[i + k] = c;
            }
#endif
          }
        } else {
          for (; i + 4 <= span; i += 4) {
            const uint16_t c0 = lut[s[i + 0]];
            const uint16_t c1 = lut[s[i + 1]];
            const uint16_t c2 = lut[s[i + 2]];
            const uint16_t c3 = lut[s[i + 3]];
            dst_row[i + 0] = c0 ? c0 : dst_row[i + 0];
            dst_row[i + 1] = c1 ? c1 : dst_row[i + 1];
            dst_row[i + 2] = c2 ? c2 : dst_row[i + 2];
            dst_row[i + 3] = c3 ? c3 : dst_row[i + 3];
          }
        }
        for (; i < span; ++i) {
          const uint16_t c = lut[s[i]];
          const uint16_t d = dst_row[i];
          dst_row[i] = c ? c : d;
        }
      } else if constexpr (Mode == BlendMode::CustomAlpha) {
        if (a == 32u) {
          return;
        }
        if (a == 0u) {
          for (int32_t i = 0; i < span; ++i) {
            const uint16_t c = lut[s[i]];
            const uint16_t d = dst_row[i];
            dst_row[i] = c ? c : d;
          }
        } else {
          int32_t i = 0;
#if defined(__aarch64__)
          const uint16x8_t mask_r = vdupq_n_u16(0x7C00u);
          const uint16x8_t mask_g = vdupq_n_u16(0x03E0u);
          const uint16x8_t mask_b = vdupq_n_u16(0x001Fu);
          const uint16_t inv16 = static_cast<uint16_t>(inv);
          const uint16_t a16 = static_cast<uint16_t>(a);
          for (; i + 8 <= span; i += 8) {
            if (zero_transparent) {
              uint64_t pix8 = 0;
              std::memcpy(&pix8, s + i, 8);
              if (pix8 == 0) {
                continue;
              }
            }
            const uint64_t lo = static_cast<uint64_t>(lut[s[i + 0]]) |
                                (static_cast<uint64_t>(lut[s[i + 1]]) << 16) |
                                (static_cast<uint64_t>(lut[s[i + 2]]) << 32) |
                                (static_cast<uint64_t>(lut[s[i + 3]]) << 48);
            const uint64_t hi = static_cast<uint64_t>(lut[s[i + 4]]) |
                                (static_cast<uint64_t>(lut[s[i + 5]]) << 16) |
                                (static_cast<uint64_t>(lut[s[i + 6]]) << 32) |
                                (static_cast<uint64_t>(lut[s[i + 7]]) << 48);
            const uint16x8_t src_v = vcombine_u16(vcreate_u16(lo), vcreate_u16(hi));
            const uint16x8_t dst_v = vld1q_u16(dst_row + i);
            const uint16x8_t zero_mask = vceqzq_u16(src_v);

            const uint16x8_t sr = vshrq_n_u16(vandq_u16(src_v, mask_r), 10);
            const uint16x8_t dr = vshrq_n_u16(vandq_u16(dst_v, mask_r), 10);
            const uint16x8_t sg = vshrq_n_u16(vandq_u16(src_v, mask_g), 5);
            const uint16x8_t dg = vshrq_n_u16(vandq_u16(dst_v, mask_g), 5);
            const uint16x8_t sb = vandq_u16(src_v, mask_b);
            const uint16x8_t db = vandq_u16(dst_v, mask_b);

            const uint16x8_t rr = vshrq_n_u16(vmlaq_n_u16(vmulq_n_u16(sr, inv16), dr, a16), 5);
            const uint16x8_t rg = vshrq_n_u16(vmlaq_n_u16(vmulq_n_u16(sg, inv16), dg, a16), 5);
            const uint16x8_t rb = vshrq_n_u16(vmlaq_n_u16(vmulq_n_u16(sb, inv16), db, a16), 5);

            const uint16x8_t blend_v = vorrq_u16(
                vorrq_u16(vshlq_n_u16(rr, 10), vshlq_n_u16(rg, 5)), rb);
            vst1q_u16(dst_row + i, vbslq_u16(zero_mask, dst_v, blend_v));
          }
#endif
          for (; i < span; ++i) {
            const uint16_t c = lut[s[i]];
            if (c) {
              const uint16_t d = dst_row[i];
              const uint32_t rb = (((c & 0x7C1Fu) * inv + (d & 0x7C1Fu) * a) >> 5) & 0x7C1Fu;
              const uint32_t g = (((c & 0x03E0u) * inv + (d & 0x03E0u) * a) >> 5) & 0x03E0u;
              dst_row[i] = static_cast<uint16_t>(rb | g);
            }
          }
        }
      } else if constexpr (Mode == BlendMode::HalfAlpha) {
        int32_t i = 0;
#if defined(__aarch64__)
        const uint16x8_t half_mask = vdupq_n_u16(kRgb555HalfMask);
        for (; i + 8 <= span; i += 8) {
          if (zero_transparent) {
            uint64_t pix8 = 0;
            std::memcpy(&pix8, s + i, 8);
            if (pix8 == 0) {
              continue;
            }
          }
          const uint64_t lo = static_cast<uint64_t>(lut[s[i + 0]]) |
                              (static_cast<uint64_t>(lut[s[i + 1]]) << 16) |
                              (static_cast<uint64_t>(lut[s[i + 2]]) << 32) |
                              (static_cast<uint64_t>(lut[s[i + 3]]) << 48);
          const uint64_t hi = static_cast<uint64_t>(lut[s[i + 4]]) |
                              (static_cast<uint64_t>(lut[s[i + 5]]) << 16) |
                              (static_cast<uint64_t>(lut[s[i + 6]]) << 32) |
                              (static_cast<uint64_t>(lut[s[i + 7]]) << 48);
          const uint16x8_t src_v = vcombine_u16(vcreate_u16(lo), vcreate_u16(hi));
          const uint16x8_t dst_v = vld1q_u16(dst_row + i);
          const uint16x8_t zero_mask = vceqzq_u16(src_v);
          const uint16x8_t blend_v = vaddq_u16(
              vandq_u16(vshrq_n_u16(dst_v, 1), half_mask),
              vandq_u16(vshrq_n_u16(src_v, 1), half_mask));
          vst1q_u16(dst_row + i, vbslq_u16(zero_mask, dst_v, blend_v));
        }
#endif
        for (; i < span; ++i) {
          const uint16_t c = lut[s[i]];
          if (c) {
            dst_row[i] = static_cast<uint16_t>(
                ((dst_row[i] >> 1) & kRgb555HalfMask) + ((c >> 1) & kRgb555HalfMask));
          }
        }
      } else if constexpr (Mode == BlendMode::Additive) {
        int32_t i = 0;
#if defined(__aarch64__)
        const uint16x8_t mask_r = vdupq_n_u16(0x7C00u);
        const uint16x8_t mask_g = vdupq_n_u16(0x03E0u);
        const uint16x8_t mask_b = vdupq_n_u16(0x001Fu);
        for (; i + 8 <= span; i += 8) {
          if (zero_transparent) {
            uint64_t pix8 = 0;
            std::memcpy(&pix8, s + i, 8);
            if (pix8 == 0) {
              continue;
            }
          }
          const uint64_t lo = static_cast<uint64_t>(lut[s[i + 0]]) |
                              (static_cast<uint64_t>(lut[s[i + 1]]) << 16) |
                              (static_cast<uint64_t>(lut[s[i + 2]]) << 32) |
                              (static_cast<uint64_t>(lut[s[i + 3]]) << 48);
          const uint64_t hi = static_cast<uint64_t>(lut[s[i + 4]]) |
                              (static_cast<uint64_t>(lut[s[i + 5]]) << 16) |
                              (static_cast<uint64_t>(lut[s[i + 6]]) << 32) |
                              (static_cast<uint64_t>(lut[s[i + 7]]) << 48);
          const uint16x8_t src_v = vcombine_u16(vcreate_u16(lo), vcreate_u16(hi));
          const uint16x8_t dst_v = vld1q_u16(dst_row + i);
          const uint16x8_t zero_mask = vceqzq_u16(src_v);
          const uint16x8_t rr = vminq_u16(
              vaddq_u16(vshrq_n_u16(vandq_u16(dst_v, mask_r), 10),
                        vshrq_n_u16(vandq_u16(src_v, mask_r), 10)),
              mask_b);
          const uint16x8_t rg = vminq_u16(
              vaddq_u16(vshrq_n_u16(vandq_u16(dst_v, mask_g), 5),
                        vshrq_n_u16(vandq_u16(src_v, mask_g), 5)),
              mask_b);
          const uint16x8_t rb = vminq_u16(
              vaddq_u16(vandq_u16(dst_v, mask_b), vandq_u16(src_v, mask_b)),
              mask_b);
          const uint16x8_t blend_v = vorrq_u16(
              vorrq_u16(vshlq_n_u16(rr, 10), vshlq_n_u16(rg, 5)), rb);
          vst1q_u16(dst_row + i, vbslq_u16(zero_mask, dst_v, blend_v));
        }
#endif
        for (; i < span; ++i) {
          const uint16_t c = lut[s[i]];
          if (c) {
            dst_row[i] = blend_pixel_555(dst_row[i], c, BlendMode::Additive, alpha_0_32);
          }
        }
      } else if constexpr (Mode == BlendMode::Subtractive) {
        int32_t i = 0;
#if defined(__aarch64__)
        const uint16x8_t mask_r = vdupq_n_u16(0x7C00u);
        const uint16x8_t mask_g = vdupq_n_u16(0x03E0u);
        const uint16x8_t mask_b = vdupq_n_u16(0x001Fu);
        for (; i + 8 <= span; i += 8) {
          if (zero_transparent) {
            uint64_t pix8 = 0;
            std::memcpy(&pix8, s + i, 8);
            if (pix8 == 0) {
              continue;
            }
          }
          const uint64_t lo = static_cast<uint64_t>(lut[s[i + 0]]) |
                              (static_cast<uint64_t>(lut[s[i + 1]]) << 16) |
                              (static_cast<uint64_t>(lut[s[i + 2]]) << 32) |
                              (static_cast<uint64_t>(lut[s[i + 3]]) << 48);
          const uint64_t hi = static_cast<uint64_t>(lut[s[i + 4]]) |
                              (static_cast<uint64_t>(lut[s[i + 5]]) << 16) |
                              (static_cast<uint64_t>(lut[s[i + 6]]) << 32) |
                              (static_cast<uint64_t>(lut[s[i + 7]]) << 48);
          const uint16x8_t src_v = vcombine_u16(vcreate_u16(lo), vcreate_u16(hi));
          const uint16x8_t dst_v = vld1q_u16(dst_row + i);
          const uint16x8_t zero_mask = vceqzq_u16(src_v);
          const uint16x8_t rr = vqsubq_u16(vandq_u16(dst_v, mask_r), vandq_u16(src_v, mask_r));
          const uint16x8_t rg = vqsubq_u16(vandq_u16(dst_v, mask_g), vandq_u16(src_v, mask_g));
          const uint16x8_t rb = vqsubq_u16(vandq_u16(dst_v, mask_b), vandq_u16(src_v, mask_b));
          const uint16x8_t blend_v = vorrq_u16(vorrq_u16(rr, rg), rb);
          vst1q_u16(dst_row + i, vbslq_u16(zero_mask, dst_v, blend_v));
        }
#endif
        for (; i < span; ++i) {
          const uint16_t c = lut[s[i]];
          if (c) {
            dst_row[i] = blend_pixel_555(dst_row[i], c, BlendMode::Subtractive, alpha_0_32);
          }
        }
      }
    } else {
      const uint8_t* __restrict s = src_row + src_x0 + (sub_w - 1 - start_local_x);
      int32_t i = 0;
      if (zero_transparent) {
        for (; i + 8 <= span; i += 8) {
          uint64_t pix8 = 0;
          std::memcpy(&pix8, s - i - 7, 8);
          if (pix8 == 0) {
            continue;
          }
          for (int k = 0; k < 8; ++k) {
            const uint16_t c = lut[s[-(i + k)]];
            if (c) {
              if constexpr (Mode == BlendMode::Opaque) {
                dst_row[i + k] = c;
              } else {
                dst_row[i + k] = blend_pixel_555(dst_row[i + k], c, Mode, alpha_0_32);
              }
            }
          }
        }
      }
      for (; i < span; ++i) {
        const uint16_t c = lut[s[-i]];
        if (c) {
          if constexpr (Mode == BlendMode::Opaque) {
            dst_row[i] = c;
          } else {
            dst_row[i] = blend_pixel_555(dst_row[i], c, Mode, alpha_0_32);
          }
        }
      }
    }
  }
}

void blit_subrect_555_banded(
    Framebuffer555& fb,
    const DecodedImage& img,
    const std::array<uint16_t, kPaletteColors>& lut,
    int32_t dst_x,
    int32_t dst_y,
    int32_t src_x0,
    int32_t src_y0,
    int32_t sub_w,
    int32_t sub_h,
    bool flip_x,
    bool flip_y,
    BlendMode blend,
    int32_t alpha_0_32,
    int32_t band_y0,
    int32_t band_y1) {
  if (img.width == 0 || img.height == 0 || sub_w <= 0 || sub_h <= 0) {
    return;
  }
  const int32_t iw = static_cast<int32_t>(img.width);
  const int32_t ih = static_cast<int32_t>(img.height);
  if (src_x0 < 0 || src_y0 < 0 || src_x0 + sub_w > iw || src_y0 + sub_h > ih) {
    return;
  }
  if (img.pixels.size() < static_cast<size_t>(iw) * static_cast<size_t>(ih)) {
    return;
  }

  const int32_t clip_x0 = std::max<int32_t>(0, dst_x);
  const int32_t clip_y0 = std::max<int32_t>(band_y0, dst_y);
  const int32_t clip_x1 = std::min<int32_t>(kCanvasWidth, dst_x + sub_w);
  const int32_t clip_y1 = std::min<int32_t>(band_y1, dst_y + sub_h);
  if (clip_x0 >= clip_x1 || clip_y0 >= clip_y1) {
    return;
  }

  const uint8_t* px = img.pixels.data();
  uint16_t* dst_buf = fb.pixels.data();
  const uint16_t* lut_ptr = lut.data();

#define DISPATCH_BLIT(MODE)                                                                     \
  if (flip_x) {                                                                                 \
    blit_subrect_loop<MODE, true>(dst_buf, px, lut_ptr, iw, dst_x, dst_y, src_x0, src_y0,       \
                                  sub_w, sub_h, clip_x0, clip_y0, clip_x1, clip_y1, flip_y,     \
                                  alpha_0_32);                                                  \
  } else {                                                                                      \
    blit_subrect_loop<MODE, false>(dst_buf, px, lut_ptr, iw, dst_x, dst_y, src_x0, src_y0,      \
                                   sub_w, sub_h, clip_x0, clip_y0, clip_x1, clip_y1, flip_y,    \
                                   alpha_0_32);                                                 \
  }

  switch (blend) {
    case BlendMode::Opaque:
      DISPATCH_BLIT(BlendMode::Opaque);
      break;
    case BlendMode::HalfAlpha:
      DISPATCH_BLIT(BlendMode::HalfAlpha);
      break;
    case BlendMode::Additive:
      DISPATCH_BLIT(BlendMode::Additive);
      break;
    case BlendMode::Subtractive:
      DISPATCH_BLIT(BlendMode::Subtractive);
      break;
    case BlendMode::CustomAlpha:
      DISPATCH_BLIT(BlendMode::CustomAlpha);
      break;
  }
#undef DISPATCH_BLIT
}

void blit_subrect_555(
    Framebuffer555& fb,
    const DecodedImage& img,
    const std::array<uint16_t, kPaletteColors>& lut,
    int32_t dst_x,
    int32_t dst_y,
    int32_t src_x0,
    int32_t src_y0,
    int32_t sub_w,
    int32_t sub_h,
    bool flip_x,
    bool flip_y,
    BlendMode blend,
    int32_t alpha_0_32) {
  blit_subrect_555_banded(fb, img, lut, dst_x, dst_y, src_x0, src_y0, sub_w, sub_h,
                          flip_x, flip_y, blend, alpha_0_32, 0, kCanvasHeight);
}

void fill_rect_555(Framebuffer555& fb, int32_t x, int32_t y, int32_t w, int32_t h,
                   bool half_blend, uint16_t color555) {
  const int32_t x0 = std::max<int32_t>(0, x);
  const int32_t y0 = std::max<int32_t>(0, y);
  const int32_t x1 = std::min<int32_t>(kCanvasWidth, x + w);
  const int32_t y1 = std::min<int32_t>(kCanvasHeight, y + h);
  if (x0 >= x1 || y0 >= y1) {
    return;
  }
  const uint16_t half_c = static_cast<uint16_t>((color555 >> 1) & kRgb555HalfMask);
  for (int32_t py = y0; py < y1; ++py) {
    uint16_t* row = fb.pixels.data() + static_cast<size_t>(py) * kCanvasWidth;
    if (half_blend) {
      for (int32_t px = x0; px < x1; ++px) {
        row[px] = static_cast<uint16_t>(((row[px] >> 1) & kRgb555HalfMask) + half_c);
      }
    } else {
      for (int32_t px = x0; px < x1; ++px) {
        row[px] = color555;
      }
    }
  }
}

void draw_box_outline_555(Framebuffer555& fb, int32_t x, int32_t y, int32_t w, int32_t h,
                          uint16_t color555) {
  if (w <= 0 || h <= 0) {
    return;
  }
  fill_rect_555(fb, x, y, w, 1, false, color555);
  fill_rect_555(fb, x, y + h - 1, w, 1, false, color555);
  fill_rect_555(fb, x, y, 1, h, false, color555);
  fill_rect_555(fb, x + w - 1, y, 1, h, false, color555);
}

const CommonBank* select_bank(const MatchAssets& assets, ActorSubtype subtype, int32_t slot_idx) {
  switch (subtype) {
    case ActorSubtype::Fighter:
    case ActorSubtype::SubObject:
    case ActorSubtype::OverlayChild:
      if (slot_idx >= 0 && slot_idx < kMaxPlayerSlots && assets.players[slot_idx]) {
        return &assets.players[slot_idx]->bank;
      }
      return nullptr;
    case ActorSubtype::KgtHud:
      return assets.kgt ? &assets.kgt->bank : nullptr;
    case ActorSubtype::Demo:
      return assets.demo ? &assets.demo->bank : nullptr;
    case ActorSubtype::Stage:
      return assets.stage ? &assets.stage->bank : nullptr;
  }
  return nullptr;
}

const CodeBlock* find_step_i_block(const CommonBank& bank, const Object& obj) {
  if (obj.has_rc_override) {
    return &obj.rc_override_block;
  }
  int32_t skill_start = 0;
  int32_t skill_end = static_cast<int32_t>(bank.blocks.size());
  if (obj.action_id >= 0 && static_cast<size_t>(obj.action_id) < bank.skills.size()) {
    skill_start = static_cast<int32_t>(bank.skills[static_cast<size_t>(obj.action_id)].start_block);
    if (static_cast<size_t>(obj.action_id) + 1U < bank.skills.size()) {
      skill_end = static_cast<int32_t>(bank.skills[static_cast<size_t>(obj.action_id) + 1U].start_block);
    }
  }
  if (obj.step > skill_start && static_cast<size_t>(obj.step - 1) < bank.blocks.size()) {
    const CodeBlock& b = bank.blocks[static_cast<size_t>(obj.step - 1)];
    if (b.opcode() == Opcode::I) {
      return &b;
    }
  }
  if (obj.step >= skill_start && obj.step < skill_end &&
      static_cast<size_t>(obj.step) < bank.blocks.size()) {
    const CodeBlock& b = bank.blocks[static_cast<size_t>(obj.step)];
    if (b.opcode() == Opcode::I) {
      return &b;
    }
  }
  return nullptr;
}

struct AfterimageSnapshot {
  int32_t x = 0;
  int32_t y = 0;
  int32_t step = 0;
  int32_t facing = 0;
  int32_t action_id = 0;
  std::array<int32_t, 4> tint_rgba{};
  bool valid = false;
};

struct AfterimageHistoryRing {
  static constexpr size_t kCap = 100;
  int32_t owner_obj_idx = -1;
  uint64_t last_tick = UINT64_MAX;
  size_t write_idx = 0;
  std::array<AfterimageSnapshot, kCap> ring{};
};

std::array<AfterimageHistoryRing, kMaxAfterimages + 1>& get_afterimage_histories() {
  static thread_local std::array<AfterimageHistoryRing, kMaxAfterimages + 1> s_hist{};
  return s_hist;
}

void compute_actor_screen_pos(
    const Object& obj,
    const CodeBlock& step_i,
    int32_t img_w,
    int32_t img_h,
    int32_t cam_x,
    int32_t cam_y,
    int32_t shake_x,
    int32_t shake_y,
    bool facing_flip,
    int32_t& out_sx,
    int32_t& out_sy,
    bool& out_flip_x,
    bool& out_flip_y) {
  const uint16_t packed = step_i.u16(3);
  bool turn_x = ((packed >> 14) & 1u) != 0;
  const bool turn_y = ((packed >> 15) & 1u) != 0;
  const int32_t off_x = step_i.i16(5);
  const int32_t off_y = step_i.i16(7);
  const bool ignore_dir = (step_i.u8(9) & 1u) != 0;
  const bool world_cam_rel = (obj.obj_flags & 0x40000000u) != 0;

  int32_t sx = 0;
  int32_t sy = 0;

  if (obj.actor_subtype == ActorSubtype::Fighter ||
      obj.actor_subtype == ActorSubtype::SubObject ||
      obj.actor_subtype == ActorSubtype::OverlayChild) {
    if (obj.hitstop == -1) {
      // Throw-caught via Opcode::RC: top-left anchored common_images (FUN_0040cc30)
      const bool rc_flip_x = !facing_flip;
      if (!rc_flip_x) {
        sx = obj.x.to_int() + off_x;
      } else {
        sx = obj.x.to_int() - off_x - img_w;
      }
      if (!turn_y) {
        sy = obj.y.to_int() + off_y;
      } else {
        sy = obj.y.to_int() - off_y - img_h;
      }
      if (world_cam_rel) {
        sx -= cam_x;
        sy -= cam_y;
      }
      sx += shake_x;
      sy += shake_y;
      out_sx = sx;
      out_sy = sy;
      out_flip_x = rc_flip_x;
      out_flip_y = turn_y;
      return;
    }
    if (!facing_flip || ignore_dir) {
      sx = obj.x.to_int() + off_x - (img_w >> 1);
    } else {
      sx = obj.x.to_int() - off_x + (img_w >> 1) - img_w;
      turn_x = !turn_x;
    }
    sy = obj.y.to_int() + off_y - img_h;
    if (world_cam_rel) {
      sx -= (cam_x + shake_x);
      sy -= (cam_y + shake_y);
    }
  } else {
    // Subtypes 2 (KgtHud) & 3 (Demo): top-left aligned
    if (!facing_flip || ignore_dir) {
      sx = obj.x.to_int() + off_x;
    } else {
      sx = obj.x.to_int() - off_x - img_w;
      turn_x = !turn_x;
    }
    sy = obj.y.to_int() + off_y;
    if (world_cam_rel) {
      sx -= (cam_x + shake_x);
      sy -= (cam_y + shake_y);
    }
  }

  out_sx = sx;
  out_sy = sy;
  out_flip_x = turn_x;
  out_flip_y = turn_y;
}

using Lut256 = std::array<uint16_t, kPaletteColors>;

bool check_no_zero_lut(const Lut256& lut) {
  if (lut[0] == 0) {
    return false;
  }
  for (int k = 1; k < kPaletteColors; ++k) {
    if (lut[k] == 0) {
      return false;
    }
  }
  return true;
}

struct BlitCmd {
  const DecodedImage* img = nullptr;
  std::shared_ptr<const DecodedImage> img_owner{};
  uint16_t lut_idx = 0;
  bool no_zero_lut = false;
  bool flip_x = false;
  bool flip_y = false;
  int32_t dst_x = 0;
  int32_t dst_y = 0;
  int32_t src_x0 = 0;
  int32_t src_y0 = 0;
  int32_t sub_w = 0;
  int32_t sub_h = 0;
  BlendMode blend = BlendMode::Opaque;
  int32_t alpha = 0;
};

void execute_band(Framebuffer555& fb, const std::vector<BlitCmd>& cmds,
                  const std::vector<Lut256>& luts,
                  int32_t band_y0, int32_t band_y1, bool clear_band) {
  bool need_clear = clear_band;
  if (need_clear && !cmds.empty()) {
    const BlitCmd& first = cmds[0];
    if (first.blend == BlendMode::Opaque && first.no_zero_lut &&
        !first.flip_x && !first.flip_y &&
        first.dst_x <= 0 && first.dst_x + first.sub_w >= kCanvasWidth &&
        first.dst_y <= band_y0 && first.dst_y + first.sub_h >= band_y1) {
      need_clear = false;
    }
  }
  if (need_clear) {
    std::fill(fb.pixels.begin() + static_cast<size_t>(band_y0) * kCanvasWidth,
              fb.pixels.begin() + static_cast<size_t>(band_y1) * kCanvasWidth,
              uint16_t{0});
  }
  for (const BlitCmd& c : cmds) {
    if (c.dst_y >= band_y1 || c.dst_y + c.sub_h <= band_y0) {
      continue;
    }
    blit_subrect_555_banded(
        fb, *c.img, luts[c.lut_idx], c.dst_x, c.dst_y, c.src_x0, c.src_y0, c.sub_w, c.sub_h,
        c.flip_x, c.flip_y, c.blend, c.alpha, band_y0, band_y1);
  }
}

class BandPool {
 public:
  static constexpr int kBands = 4;
  static constexpr int kWorkers = kBands - 1;

  BandPool() {
    for (int i = 0; i < kWorkers; ++i) {
      threads_[i] = std::thread([this, band = i + 1]() { worker_loop(band); });
    }
  }

  ~BandPool() {
    {
      std::lock_guard<std::mutex> lk(mu_);
      stop_ = true;
      ++epoch_;
    }
    cv_start_.notify_all();
    for (auto& t : threads_) {
      if (t.joinable()) {
        t.join();
      }
    }
  }

  void run(Framebuffer555& fb, const std::vector<BlitCmd>& cmds,
           const std::vector<Lut256>& luts, bool clear_fb) {
    const int32_t band_h = kCanvasHeight / kBands;
    {
      std::lock_guard<std::mutex> lk(mu_);
      job_fb_ = &fb;
      job_cmds_ = &cmds;
      job_luts_ = &luts;
      job_clear_ = clear_fb;
      done_count_.store(0, std::memory_order_relaxed);
      ++epoch_;
    }
    cv_start_.notify_all();

    // Main thread executes band 0
    execute_band(fb, cmds, luts, 0, band_h, clear_fb);

    while (done_count_.load(std::memory_order_acquire) < kWorkers) {
      std::unique_lock<std::mutex> lk(done_mu_);
      if (done_count_.load(std::memory_order_acquire) < kWorkers) {
        cv_done_.wait(lk, [&]() { return done_count_.load(std::memory_order_acquire) >= kWorkers; });
      }
    }
  }

 private:
  void worker_loop(int band) {
    const int32_t band_h = kCanvasHeight / kBands;
    const int32_t y0 = band * band_h;
    const int32_t y1 = (band == kBands - 1) ? kCanvasHeight : (y0 + band_h);
    uint64_t seen_epoch = 0;

    while (true) {
      Framebuffer555* fb = nullptr;
      const std::vector<BlitCmd>* cmds = nullptr;
      const std::vector<Lut256>* luts = nullptr;
      bool clear_fb = false;
      {
        std::unique_lock<std::mutex> lk(mu_);
        cv_start_.wait(lk, [&]() { return epoch_ != seen_epoch; });
        seen_epoch = epoch_;
        if (stop_) {
          return;
        }
        fb = job_fb_;
        cmds = job_cmds_;
        luts = job_luts_;
        clear_fb = job_clear_;
      }

      execute_band(*fb, *cmds, *luts, y0, y1, clear_fb);

      if (done_count_.fetch_add(1, std::memory_order_release) + 1 == kWorkers) {
        std::lock_guard<std::mutex> lk(done_mu_);
        cv_done_.notify_one();
      }
    }
  }

  std::mutex mu_;
  std::condition_variable cv_start_;
  std::mutex done_mu_;
  std::condition_variable cv_done_;
  uint64_t epoch_ = 0;
  bool stop_ = false;
  Framebuffer555* job_fb_ = nullptr;
  const std::vector<BlitCmd>* job_cmds_ = nullptr;
  const std::vector<Lut256>* job_luts_ = nullptr;
  bool job_clear_ = false;
  std::atomic<int> done_count_{0};
  std::thread threads_[kWorkers];
};

BandPool& get_band_pool() {
  static BandPool pool;
  return pool;
}

void flush_blit_batch(Framebuffer555& fb, std::vector<BlitCmd>& cmds,
                      std::vector<Lut256>& luts, bool& need_clear) {
  if (cmds.empty()) {
    if (need_clear) {
      fb.clear(0);
      need_clear = false;
    }
    luts.clear();
    return;
  }
  if (cmds.size() >= 6) {
    get_band_pool().run(fb, cmds, luts, need_clear);
  } else {
    execute_band(fb, cmds, luts, 0, kCanvasHeight, need_clear);
  }
  need_clear = false;
  cmds.clear();
  luts.clear();
}

void emit_hud_or_sprite_cmd(
    std::vector<BlitCmd>& cmds,
    const SimState& state,
    const Object& obj,
    const std::shared_ptr<const DecodedImage>& img_sp,
    uint16_t lut_idx,
    bool no_zero_lut,
    int32_t sx,
    int32_t sy,
    bool flip_x,
    bool flip_y,
    BlendMode blend,
    int32_t alpha) {
  const DecodedImage& img = *img_sp;
  const int32_t iw = static_cast<int32_t>(img.width);
  const int32_t ih = static_cast<int32_t>(img.height);

  if (obj.actor_subtype == ActorSubtype::KgtHud &&
      (obj.generic_state == 10 || obj.generic_state == 11 ||
       obj.generic_state == 20 || obj.generic_state == 21)) {
    const int32_t slot_idx = (obj.generic_state == 10 || obj.generic_state == 20) ? 0 : 1;
    const PlayerSlot& ps = state.players[slot_idx];
    if (!ps.loaded) {
      return;
    }
    int32_t num = 0;
    int32_t den = 1;
    if (obj.generic_state == 10 || obj.generic_state == 11) {
      num = ps.hp;
      den = std::max<int32_t>(1, ps.max_hp);
    } else {
      num = ps.sp_sub;
      den = std::max<int32_t>(1, ps.sp_max_sub);
    }
    const int32_t bar_w = std::clamp<int32_t>(
        static_cast<int32_t>((static_cast<int64_t>(num) * iw) / den), 0, iw);
    if (bar_w <= 0) {
      return;
    }
    BlitCmd cmd{};
    cmd.img = img_sp.get();
    cmd.img_owner = img_sp;
    cmd.lut_idx = lut_idx;
    cmd.no_zero_lut = no_zero_lut;
    cmd.dst_y = sy;
    cmd.src_y0 = 0;
    cmd.sub_w = bar_w;
    cmd.sub_h = ih;
    cmd.flip_x = flip_x;
    cmd.flip_y = flip_y;
    cmd.blend = blend;
    cmd.alpha = alpha;
    if (obj.generic_state == 10 || obj.generic_state == 20) {
      const int32_t crop_left = iw - bar_w;
      cmd.dst_x = sx + crop_left;
      cmd.src_x0 = crop_left;
    } else {
      cmd.dst_x = sx;
      cmd.src_x0 = 0;
    }
    cmds.push_back(cmd);
    return;
  }

  BlitCmd cmd{};
  cmd.img = img_sp.get();
  cmd.img_owner = img_sp;
  cmd.lut_idx = lut_idx;
  cmd.no_zero_lut = no_zero_lut;
  cmd.dst_x = sx;
  cmd.dst_y = sy;
  cmd.src_x0 = 0;
  cmd.src_y0 = 0;
  cmd.sub_w = iw;
  cmd.sub_h = ih;
  cmd.flip_x = flip_x;
  cmd.flip_y = flip_y;
  cmd.blend = blend;
  cmd.alpha = alpha;
  cmds.push_back(cmd);
}

void emit_afterimages(
    std::vector<BlitCmd>& cmds,
    std::vector<Lut256>& luts,
    const SimState& state,
    int32_t obj_idx,
    const Object& obj,
    const CommonBank& bank,
    const Palette256& base_pal,
    SpriteCache& cache) {
  if (obj.afterimage_slot == 0 || obj.afterimage_slot > kMaxAfterimages) {
    return;
  }
  const AfterimageTrail& trail = state.afterimages[obj.afterimage_slot];
  if (!trail.active || trail.num == 0) {
    return;
  }

  auto& histories = get_afterimage_histories();
  auto& hist = histories[obj.afterimage_slot];
  if (hist.owner_obj_idx != obj_idx || state.tick_count <= 1 ||
      (hist.last_tick != UINT64_MAX && state.tick_count > hist.last_tick + 2)) {
    hist.owner_obj_idx = obj_idx;
    hist.write_idx = 0;
    hist.last_tick = UINT64_MAX;
    for (auto& s : hist.ring) {
      s.valid = false;
    }
  }

  const int32_t cam_x = state.cam_x;
  const int32_t cam_y = state.cam_y;
  const int32_t shake_x = state.shake[0].current_offset;
  const int32_t shake_y = state.shake[1].current_offset;

  const size_t count = std::min<size_t>(trail.num, AfterimageHistoryRing::kCap);
  const size_t step_interval = std::max<size_t>(1, trail.time);
  const BlendMode ai_blend = static_cast<BlendMode>(std::clamp<int32_t>(trail.fade_type, 0, 4));
  const std::array<int32_t, 4> fixed_tint = {
      trail.rgba[0], trail.rgba[1], trail.rgba[2], std::clamp<int32_t>(trail.rgba[3], 0, 32)};

  for (size_t i = 0; i < count; ++i) {
    const size_t back = (i + 1) * step_interval;
    if (back > AfterimageHistoryRing::kCap) {
      break;
    }
    const size_t idx = (hist.write_idx + AfterimageHistoryRing::kCap - back) % AfterimageHistoryRing::kCap;
    const AfterimageSnapshot& snap = hist.ring[idx];
    if (!snap.valid || snap.step <= 0 || static_cast<size_t>(snap.step - 1) >= bank.blocks.size()) {
      continue;
    }
    const CodeBlock& step_i = bank.blocks[static_cast<size_t>(snap.step - 1)];
    if (step_i.opcode() != Opcode::I) {
      continue;
    }
    const uint32_t img_idx = step_i.u16(3) & 0x1FFFu;
    auto img = cache.get_or_decode_shared(bank, img_idx);
    if (!img || img->width == 0 || img->height == 0) {
      continue;
    }

    std::array<int32_t, 4> tint = snap.tint_rgba;
    uint8_t mode = trail.color_opt;
    if (mode == 3) {
      mode = (state.tick_count & 1u) ? 1 : 2;
    }
    if (mode == 1) {
      tint = fixed_tint;
    } else if (mode == 2) {
      const int32_t denom = std::max<int32_t>(1, static_cast<int32_t>(count * step_interval));
      const int32_t pct = std::clamp<int32_t>(static_cast<int32_t>((back * 100) / static_cast<size_t>(denom)), 0, 100);
      const int32_t inv = 100 - pct;
      for (int c = 0; c < 4; ++c) {
        tint[c] = (fixed_tint[c] * inv + snap.tint_rgba[c] * pct) / 100;
      }
    } else if (mode == 4) {
      const int32_t pct = static_cast<int32_t>((snap.x ^ (snap.y >> 4) ^ static_cast<int32_t>(state.tick_count * 17)) & 0x3F);
      const int32_t p100 = std::min<int32_t>(pct * 100 / 63, 100);
      const int32_t inv = 100 - p100;
      for (int c = 0; c < 4; ++c) {
        tint[c] = (fixed_tint[c] * inv + snap.tint_rgba[c] * p100) / 100;
      }
    }

    const Palette256& pal = img->private_palette.has_value() ? *img->private_palette : base_pal;
    const uint16_t lut_idx = static_cast<uint16_t>(luts.size());
    luts.emplace_back();
    SoftwareRenderer555::build_tinted_lut555(pal, tint, luts.back());
    const bool no_zero = check_no_zero_lut(luts.back());

    Object ghost = obj;
    ghost.x = Fixed16_16{snap.x};
    ghost.y = Fixed16_16{snap.y};
    int32_t sx = 0, sy = 0;
    bool fx = false, fy = false;
    compute_actor_screen_pos(ghost, step_i, static_cast<int32_t>(img->width),
                             static_cast<int32_t>(img->height), cam_x, cam_y,
                             shake_x, shake_y, snap.facing != 0, sx, sy, fx, fy);
    BlitCmd cmd{};
    cmd.img = img.get();
    cmd.img_owner = img;
    cmd.lut_idx = lut_idx;
    cmd.no_zero_lut = no_zero;
    cmd.dst_x = sx;
    cmd.dst_y = sy;
    cmd.sub_w = static_cast<int32_t>(img->width);
    cmd.sub_h = static_cast<int32_t>(img->height);
    cmd.flip_x = fx;
    cmd.flip_y = fy;
    cmd.blend = ai_blend;
    cmd.alpha = tint[3];
    cmds.push_back(cmd);
  }

  // Record current frame once per tick
  if (hist.last_tick != state.tick_count) {
    hist.last_tick = state.tick_count;
    hist.ring[hist.write_idx] = AfterimageSnapshot{
        obj.x.raw, obj.y.raw, obj.step, obj.facing, obj.action_id, obj.tint_rgba, true};
    hist.write_idx = (hist.write_idx + 1) % AfterimageHistoryRing::kCap;
  }
}

void emit_stage_object(
    std::vector<BlitCmd>& cmds,
    std::vector<Lut256>& luts,
    const SimState& state,
    const Object& obj,
    const CommonBank& bank,
    const CodeBlock& step_i,
    SpriteCache& cache) {
  const uint16_t packed = step_i.u16(3);
  const uint32_t img_idx = packed & 0x1FFFu;
  auto img = cache.get_or_decode_shared(bank, img_idx);
  if (!img || img->width == 0 || img->height == 0) {
    return;
  }

  const Palette256& pal = img->private_palette.has_value() ? *img->private_palette : bank.global_palettes[0];
  const uint16_t lut_idx = static_cast<uint16_t>(luts.size());
  luts.emplace_back();
  SoftwareRenderer555::build_tinted_lut555(pal, obj.tint_rgba, luts.back());
  const bool no_zero = check_no_zero_lut(luts.back());

  uint8_t stage_flags = 0;
  int16_t px = 0;
  int16_t py = 0;
  if (obj.action_id >= 0 && static_cast<size_t>(obj.action_id) < bank.skills.size()) {
    const uint16_t sb = bank.skills[static_cast<size_t>(obj.action_id)].start_block;
    if (sb < bank.blocks.size() && bank.blocks[sb].opcode() == Opcode::Settings) {
      stage_flags = bank.blocks[sb].u8(1);
      px = bank.blocks[sb].i16(2);
      py = bank.blocks[sb].i16(4);
    }
  }

  const int32_t iw = static_cast<int32_t>(img->width);
  const int32_t ih = static_cast<int32_t>(img->height);
  bool turn_x = ((packed >> 14) & 1u) != 0;
  const bool turn_y = ((packed >> 15) & 1u) != 0;
  const int32_t off_x = step_i.i16(5);
  const int32_t off_y = step_i.i16(7);
  const bool ignore_dir = (step_i.u8(9) & 1u) != 0;

  int32_t sx = obj.x.to_int() + state.shake[0].current_offset;
  if (obj.facing != 0 && !ignore_dir) {
    sx -= off_x + iw;
    turn_x = !turn_x;
  } else {
    sx += off_x;
  }
  int32_t sy = obj.y.to_int() + off_y + state.shake[1].current_offset;

  // Exact FM2K parallax math (0x40d4b0 / 0x40d850)
  if (stage_flags & 0x08u) {
    sx += (state.cam_x * (-static_cast<int32_t>(px))) / 100;
    if (px < 0) {
      sx += (std::abs(static_cast<int32_t>(px)) * -64) / 10;
    }
  }
  if (stage_flags & 0x10u) {
    sy += (state.cam_y * (-static_cast<int32_t>(py))) / 100;
    if (py < 0) {
      sy += (std::abs(static_cast<int32_t>(py)) * -48) / 10;
    }
  }

  const BlendMode blend = static_cast<BlendMode>(std::clamp<int32_t>(obj.blend_mode, 0, 4));
  const int32_t alpha = obj.tint_rgba[3];

  const bool tile_x = (stage_flags & 0x02u) != 0;
  const bool tile_y = (stage_flags & 0x04u) != 0;

  if (tile_x) {
    while (sx > 0) {
      sx -= iw;
    }
  }
  if (tile_y) {
    while (sy > 0) {
      sy -= ih;
    }
  }

  for (int32_t ty = sy; ty < kCanvasHeight; ty += ih) {
    for (int32_t tx = sx; tx < kCanvasWidth; tx += iw) {
      BlitCmd cmd{};
      cmd.img = img.get();
      cmd.img_owner = img;
      cmd.lut_idx = lut_idx;
      cmd.no_zero_lut = no_zero;
      cmd.dst_x = tx;
      cmd.dst_y = ty;
      cmd.sub_w = iw;
      cmd.sub_h = ih;
      cmd.flip_x = turn_x;
      cmd.flip_y = turn_y;
      cmd.blend = blend;
      cmd.alpha = alpha;
      cmds.push_back(cmd);
      if (!tile_x) {
        break;
      }
    }
    if (!tile_y) {
      break;
    }
  }
}

const DecodedImage& get_builtin_shadow_image() {
  static const DecodedImage img = []() {
    DecodedImage d{};
    d.width = 128;
    d.height = 32;
    d.palette_type = 0;
    d.pixels.resize(static_cast<size_t>(d.width) * d.height, 0U);
    constexpr float kCx = 56.0f;
    constexpr float kCy = 16.0f;
    constexpr float kRx = 48.0f;
    constexpr float kRy = 11.5f;
    for (uint32_t y = 0; y < d.height; ++y) {
      const float dy = (static_cast<float>(y) + 0.5f - kCy) / kRy;
      for (uint32_t x = 0; x < d.width; ++x) {
        const float dx = (static_cast<float>(x) + 0.5f - kCx) / kRx;
        const float dist2 = dx * dx + dy * dy;
        if (dist2 < 1.0f) {
          const float falloff = 1.0f - dist2;
          const int32_t level = std::clamp<int32_t>(static_cast<int32_t>(falloff * falloff * 18.0f + 0.5f), 0, 31);
          d.pixels[static_cast<size_t>(y) * d.width + x] = static_cast<uint8_t>(level);
        }
      }
    }
    return d;
  }();
  return img;
}

void draw_floating_mini_hp_bars(Framebuffer555& fb, const SimState& state) {
  if (state.mode != GameMode::ArcadeStory || state.screen_id != ScreenId::VsMatch) {
    return;
  }
  for (int32_t s = 0; s < kMaxPlayerSlots; ++s) {
    const PlayerSlot& ps = state.players[s];
    if (!ps.loaded || ps.main_obj_idx < 0 || ps.main_obj_idx >= kMaxObjects || ps.max_hp <= 0) {
      continue;
    }
    const Object& obj = state.objects[ps.main_obj_idx];
    if (obj.type == ObjectType::Free) {
      continue;
    }
    const int32_t bx = obj.x.to_int() - state.cam_x - 25;
    const int32_t by = obj.y.to_int() - state.cam_y - 110;
    fill_rect_555(fb, bx, by, 50, 10, true, 0x0000);
    const int32_t w_hp = std::clamp<int32_t>((ps.hp * 50) / ps.max_hp, 0, 50);
    const int32_t w_red = std::clamp<int32_t>(((ps.red_hp - ps.hp) * 50) / ps.max_hp, 0, 50 - w_hp);
    if (w_hp > 0) {
      fill_rect_555(fb, bx, by + 1, w_hp, 8, false, pack_rgb555(0, 31, 0));
    }
    if (w_red > 0) {
      fill_rect_555(fb, bx + w_hp, by + 1, w_red, 8, false, pack_rgb555(31, 0, 0));
    }
  }
}

}  // namespace

void Framebuffer555::to_rgba8888(std::vector<uint8_t>& out_rgba) const {
  out_rgba.resize(static_cast<size_t>(kCanvasPixels) * 4u);
  for (size_t i = 0; i < kCanvasPixels; ++i) {
    const uint16_t p = pixels[i];
    const uint8_t r5 = r5_of(p);
    const uint8_t g5 = g5_of(p);
    const uint8_t b5 = b5_of(p);
    out_rgba[i * 4 + 0] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
    out_rgba[i * 4 + 1] = static_cast<uint8_t>((g5 << 3) | (g5 >> 2));
    out_rgba[i * 4 + 2] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
    out_rgba[i * 4 + 3] = 0xFFu;
  }
}

void SoftwareRenderer555::build_tinted_lut555(
    const Palette256& pal,
    const std::array<int32_t, 4>& tint_rgba,
    std::array<uint16_t, kPaletteColors>& out_lut) {
  for (size_t i = 0; i < kPaletteColors; ++i) {
    const PaletteEntry& c = pal.colors[i];
    if (c.r == 0 && c.g == 0 && c.b == 0) {
      out_lut[i] = 0x0000u;
      continue;
    }
    const int32_t r5 = std::clamp<int32_t>((c.r >> 3) + tint_rgba[0], 0, 31);
    const int32_t g5 = std::clamp<int32_t>((c.g >> 3) + tint_rgba[1], 0, 31);
    int32_t b5 = std::clamp<int32_t>((c.b >> 3) + tint_rgba[2], 0, 31);
    if (r5 + g5 + b5 == 0) {
      b5 = 1;  // Non-black black floor: prevents opaque tinted black becoming transparent colorkey
    }
    out_lut[i] = pack_rgb555(static_cast<uint8_t>(r5), static_cast<uint8_t>(g5), static_cast<uint8_t>(b5));
  }
}

void SoftwareRenderer555::blit_sprite_555(
    Framebuffer555& fb,
    const DecodedImage& img,
    const std::array<uint16_t, kPaletteColors>& lut,
    int32_t dst_x,
    int32_t dst_y,
    bool flip_x,
    bool flip_y,
    BlendMode blend,
    int32_t alpha_0_32) {
  blit_subrect_555(
      fb, img, lut, dst_x, dst_y, 0, 0,
      static_cast<int32_t>(img.width), static_cast<int32_t>(img.height),
      flip_x, flip_y, blend, alpha_0_32);
}

void SoftwareRenderer555::blur_2x2_555(Framebuffer555& fb, int32_t passes) {
  if (passes <= 0) {
    return;
  }
  uint16_t* p = fb.pixels.data();
  for (int32_t pass = 0; pass < passes; ++pass) {
    for (int32_t y = 0; y < kCanvasHeight - 2; ++y) {
      uint16_t* row0 = p + static_cast<size_t>(y) * kCanvasWidth;
      const uint16_t* row1 = p + static_cast<size_t>(y + 1) * kCanvasWidth;
      for (int32_t x = 0; x < kCanvasWidth - 2; ++x) {
        const uint16_t p00 = (row0[x] & kRgb555BlurMask) >> 2;
        const uint16_t p10 = (row0[x + 1] & kRgb555BlurMask) >> 2;
        const uint16_t p01 = (row1[x] & kRgb555BlurMask) >> 2;
        const uint16_t p11 = (row1[x + 1] & kRgb555BlurMask) >> 2;
        row0[x] = static_cast<uint16_t>(p00 + p10 + p01 + p11);
      }
    }
  }
}

void SoftwareRenderer555::render_frame(
    const SimState& state,
    const MatchAssets& assets,
    SpriteCache& cache,
    Framebuffer555& out_fb) {
  static thread_local std::vector<BlitCmd> cmds;
  static thread_local std::vector<Lut256> luts;
  cmds.clear();
  luts.clear();
  bool need_clear = true;

  int32_t fallback_buf[kMaxObjects];
  const int32_t* order_ptr = nullptr;
  size_t order_count = 0;

  if (!state.sorted_render_order.empty()) {
    order_ptr = state.sorted_render_order.data();
    order_count = state.sorted_render_order.size();
  } else {
    int32_t head[kNumBuckets];
    int32_t tail[kNumBuckets];
    int32_t next[kMaxObjects];
    std::fill(std::begin(head), std::end(head), -1);
    std::fill(std::begin(tail), std::end(tail), -1);
    for (int32_t i = 0; i < kMaxObjects; ++i) {
      if (state.objects[i].type != ObjectType::Free &&
          state.objects[i].type != ObjectType::PendingDelete) {
        const int32_t pri = std::clamp<int32_t>(state.objects[i].priority, 0, kNumBuckets - 1);
        next[i] = -1;
        if (head[pri] < 0) {
          head[pri] = i;
          tail[pri] = i;
        } else {
          next[tail[pri]] = i;
          tail[pri] = i;
        }
      }
    }
    for (int32_t p = 0; p < kNumBuckets; ++p) {
      for (int32_t cur = head[p]; cur >= 0; cur = next[cur]) {
        fallback_buf[order_count++] = cur;
      }
    }
    order_ptr = fallback_buf;
  }

  const int32_t cam_x = state.cam_x;
  const int32_t cam_y = state.cam_y;
  const int32_t shake_x = state.shake[0].current_offset;
  const int32_t shake_y = state.shake[1].current_offset;

  for (size_t oi = 0; oi < order_count; ++oi) {
    const int32_t obj_idx = order_ptr[oi];
    if (obj_idx < 0 || obj_idx >= kMaxObjects) {
      continue;
    }
    const Object& obj = state.objects[obj_idx];
    if (obj.type == ObjectType::Free || obj.type == ObjectType::PendingDelete) {
      continue;
    }

    // Verified against 0x40cc39: img_id == 0 is no-op; img_id == -1 is banked [I] sprite;
    // img_id < -1 are special screen/FX IDs (-10 blur, -4 fade, etc.).
    if (obj.img_id == 0) {
      continue;
    }

    if (obj.img_id < -1) {
      if (obj.img_id == -10) {
        flush_blit_batch(out_fb, cmds, luts, need_clear);
        blur_2x2_555(out_fb, obj.owner_slot_idx / 20);
      } else if (obj.img_id == -4) {
        flush_blit_batch(out_fb, cmds, luts, need_clear);
        // Screen tint/fade overlay fallback when no RC_BMP_text sheet is attached
        const uint8_t r5 = static_cast<uint8_t>(std::clamp<int32_t>(obj.tint_rgba[0], 0, 31));
        const uint8_t g5 = static_cast<uint8_t>(std::clamp<int32_t>(obj.tint_rgba[1], 0, 31));
        const uint8_t b5 = static_cast<uint8_t>(std::clamp<int32_t>(obj.tint_rgba[2], 0, 31));
        const uint16_t c555 = pack_rgb555(r5, g5, b5);
        const int32_t a = std::clamp<int32_t>(obj.tint_rgba[3], 0, 32);
        const int32_t inv = 32 - a;
        for (uint16_t& dst : out_fb.pixels) {
          dst = blend_pixel_555(dst, c555, BlendMode::CustomAlpha, inv);
        }
      } else if (obj.img_id == -2) {
        // Verified against KGT2nd_GAME.EXe @ 0x0040cc30 (case -2):
        // Subtractive elliptical ground shadow for every active ScriptActor with bit 31 (0x80000000).
        const DecodedImage& shadow_img = get_builtin_shadow_image();
        for (int32_t si = 0; si < kMaxObjects; ++si) {
          const Object& target = state.objects[static_cast<size_t>(si)];
          if (target.type != ObjectType::ScriptActor ||
              target.img_id != -1 ||
              (target.obj_flags & 0x80000000U) == 0U) {
            continue;
          }
          const int32_t fade = (target.y.raw - target.floor_y.raw) / 0x100000;
          if (fade <= -31) {
            continue;
          }
          const uint16_t lut_idx = static_cast<uint16_t>(luts.size());
          luts.emplace_back();
          auto& lut = luts.back();
          lut.fill(0x0000u);
          for (int32_t v = 1; v <= 31; ++v) {
            const int32_t adj = std::clamp<int32_t>(v + fade, 0, 31);
            lut[static_cast<size_t>(v)] =
                (adj > 0) ? pack_rgb555(static_cast<uint8_t>(adj),
                                        static_cast<uint8_t>(adj),
                                        static_cast<uint8_t>(adj))
                          : 0x0000u;
          }
          BlitCmd cmd{};
          cmd.img = &shadow_img;
          cmd.lut_idx = lut_idx;
          cmd.no_zero_lut = false;
          cmd.dst_x = (target.x.to_int() - cam_x - shake_x) - 56;
          cmd.dst_y = (target.floor_y.to_int() - cam_y - shake_y) - 16;
          cmd.sub_w = static_cast<int32_t>(shadow_img.width);
          cmd.sub_h = static_cast<int32_t>(shadow_img.height);
          cmd.flip_x = false;
          cmd.flip_y = false;
          cmd.blend = BlendMode::Subtractive;
          cmd.alpha = 0;
          cmds.push_back(cmd);
        }
      }
      continue;
    }

    if (obj.img_id > 0) {
      continue;
    }

    // obj.img_id == -1: Banked Script [I] Sprite Lookup (ScriptActor only)
    if (obj.type != ObjectType::ScriptActor) {
      continue;
    }
    const CommonBank* bank = select_bank(assets, obj.actor_subtype, obj.owner_slot_idx);
    if (!bank) {
      continue;
    }
    const CodeBlock* step_i = find_step_i_block(*bank, obj);
    if (!step_i) {
      continue;
    }

    if (obj.actor_subtype == ActorSubtype::Stage) {
      emit_stage_object(cmds, luts, state, obj, *bank, *step_i, cache);
      continue;
    }

    const uint16_t packed = step_i->u16(3);
    const uint32_t img_idx = packed & 0x1FFFu;
    auto img = cache.get_or_decode_shared(*bank, img_idx);
    if (!img || img->width == 0 || img->height == 0) {
      continue;
    }

    // Select base palette (Horsies 0..7 for players, palette 0 for KGT/Demo)
    const Palette256* base_pal = &bank->global_palettes[0];
    if (obj.actor_subtype == ActorSubtype::Fighter ||
        obj.actor_subtype == ActorSubtype::SubObject ||
        obj.actor_subtype == ActorSubtype::OverlayChild) {
      if (obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
        const uint32_t pal_idx = state.players[obj.owner_slot_idx].palette_idx % kMaxPalettes;
        base_pal = &bank->global_palettes[pal_idx];
      }
    }

    if (obj.afterimage_slot != 0) {
      emit_afterimages(cmds, luts, state, obj_idx, obj, *bank, *base_pal, cache);
    }

    const Palette256& effective_pal =
        img->private_palette.has_value() ? *img->private_palette : *base_pal;
    const uint16_t lut_idx = static_cast<uint16_t>(luts.size());
    luts.emplace_back();
    build_tinted_lut555(effective_pal, obj.tint_rgba, luts.back());
    const bool no_zero = check_no_zero_lut(luts.back());

    int32_t sx = 0;
    int32_t sy = 0;
    bool flip_x = false;
    bool flip_y = false;
    compute_actor_screen_pos(
        obj, *step_i, static_cast<int32_t>(img->width), static_cast<int32_t>(img->height),
        cam_x, cam_y, shake_x, shake_y, obj.facing != 0, sx, sy, flip_x, flip_y);

    // Optional debug hitbox fill (team_and_flags bit 1)
    const bool show_debug_boxes = (obj.team_and_flags & 2u) != 0;
    if (show_debug_boxes) {
      flush_blit_batch(out_fb, cmds, luts, need_clear);
      const int32_t ox = obj.x.to_int() - cam_x - shake_x;
      const int32_t oy = obj.y.to_int() - cam_y - shake_y;
      for (int32_t bi : obj.fd_block_indices) {
        if (bi >= 0 && static_cast<size_t>(bi) < bank->blocks.size()) {
          const CodeBlock& b = bank->blocks[static_cast<size_t>(bi)];
          const int32_t bx = ox + (obj.facing ? -b.i16(1) : b.i16(1)) - b.i16(5);
          const int32_t by = oy + b.i16(3) - b.i16(7);
          fill_rect_555(out_fb, bx, by, b.i16(5) * 2, b.i16(7) * 2, true, 0x04BFu);
        }
      }
      for (int32_t bi : obj.fa_block_indices) {
        if (bi >= 0 && static_cast<size_t>(bi) < bank->blocks.size()) {
          const CodeBlock& b = bank->blocks[static_cast<size_t>(bi)];
          const int32_t bx = ox + (obj.facing ? -b.i16(1) : b.i16(1)) - b.i16(5);
          const int32_t by = oy + b.i16(3) - b.i16(7);
          fill_rect_555(out_fb, bx, by, b.i16(5) * 2, b.i16(7) * 2, true, 0x7C21u);
        }
      }
    }

    const BlendMode blend = static_cast<BlendMode>(std::clamp<int32_t>(obj.blend_mode, 0, 4));
    emit_hud_or_sprite_cmd(
        cmds, state, obj, img, lut_idx, no_zero, sx, sy, flip_x, flip_y, blend, obj.tint_rgba[3]);

    if (show_debug_boxes) {
      flush_blit_batch(out_fb, cmds, luts, need_clear);
      const int32_t ox = obj.x.to_int() - cam_x - shake_x;
      const int32_t oy = obj.y.to_int() - cam_y - shake_y;
      for (int32_t bi : obj.fd_block_indices) {
        if (bi >= 0 && static_cast<size_t>(bi) < bank->blocks.size()) {
          const CodeBlock& b = bank->blocks[static_cast<size_t>(bi)];
          const int32_t bx = ox + (obj.facing ? -b.i16(1) : b.i16(1)) - b.i16(5);
          const int32_t by = oy + b.i16(3) - b.i16(7);
          draw_box_outline_555(out_fb, bx, by, b.i16(5) * 2, b.i16(7) * 2, 0x04BFu);
        }
      }
      for (int32_t bi : obj.fa_block_indices) {
        if (bi >= 0 && static_cast<size_t>(bi) < bank->blocks.size()) {
          const CodeBlock& b = bank->blocks[static_cast<size_t>(bi)];
          const int32_t bx = ox + (obj.facing ? -b.i16(1) : b.i16(1)) - b.i16(5);
          const int32_t by = oy + b.i16(3) - b.i16(7);
          draw_box_outline_555(out_fb, bx, by, b.i16(5) * 2, b.i16(7) * 2, 0x7C21u);
        }
      }
    }
  }

  flush_blit_batch(out_fb, cmds, luts, need_clear);
  draw_floating_mini_hp_bars(out_fb, state);
}

}  // namespace fm2k
