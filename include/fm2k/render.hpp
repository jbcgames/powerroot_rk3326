#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

#include "fm2k/core.hpp"
#include "fm2k/formats.hpp"
#include "fm2k/types.hpp"
#include "fm2k/vm.hpp"

namespace fm2k {

enum class BlendMode : int32_t {
  Opaque = 0,
  HalfAlpha = 1,
  Additive = 2,
  Subtractive = 3,
  CustomAlpha = 4,
};

struct Framebuffer555 {
  std::array<uint16_t, kCanvasPixels> pixels{};

  void clear(uint16_t color555 = 0) { pixels.fill(color555); }
  uint32_t crc32() const {
    return crc32_ieee({reinterpret_cast<const uint8_t*>(pixels.data()), pixels.size() * sizeof(uint16_t)});
  }
  void to_rgba8888(std::vector<uint8_t>& out_rgba) const;
};

inline constexpr uint16_t pack_rgb555(uint8_t r5, uint8_t g5, uint8_t b5) {
  return static_cast<uint16_t>(((r5 & 0x1F) << 10) | ((g5 & 0x1F) << 5) | (b5 & 0x1F));
}

class IRenderer {
 public:
  virtual ~IRenderer() = default;
  virtual void render_frame(
      const SimState& state,
      const MatchAssets& assets,
      SpriteCache& cache,
      Framebuffer555& out_fb) = 0;
};

class SoftwareRenderer555 final : public IRenderer {
 public:
  void render_frame(
      const SimState& state,
      const MatchAssets& assets,
      SpriteCache& cache,
      Framebuffer555& out_fb) override;

  static void build_tinted_lut555(
      const Palette256& pal,
      const std::array<int32_t, 4>& tint_rgba,
      std::array<uint16_t, kPaletteColors>& out_lut);

  static void blit_sprite_555(
      Framebuffer555& fb,
      const DecodedImage& img,
      const std::array<uint16_t, kPaletteColors>& lut,
      int32_t dst_x,
      int32_t dst_y,
      bool flip_x,
      bool flip_y,
      BlendMode blend,
      int32_t alpha_0_32);

  static void blur_2x2_555(Framebuffer555& fb, int32_t passes);
};

}  // namespace fm2k
