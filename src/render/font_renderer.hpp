#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "fm2k/render.hpp"

namespace fm2k::render {

struct CachedGlyph {
  int32_t width = 0;
  int32_t height = 0;
  int32_t xoff = 0;
  int32_t yoff = 0;
  int32_t advance = 0;
  std::vector<uint8_t> alpha;
};

/// Shift-JIS / UTF-8 TrueType text renderer backed by stb_truetype.h + BIZUDGothic-Regular.ttf.
class FontRenderer {
 public:
  FontRenderer();
  ~FontRenderer();

  FontRenderer(const FontRenderer&) = delete;
  FontRenderer& operator=(const FontRenderer&) = delete;

  bool load_ttf(const std::string& ttf_path);
  bool is_loaded() const { return loaded_; }

  bool has_glyph(uint32_t codepoint) const;

  void draw_text_utf8(
      Framebuffer555& fb,
      int32_t x,
      int32_t y,
      std::string_view utf8,
      int32_t pixel_height,
      uint16_t color555,
      bool drop_shadow = true);

  void draw_text_cp932(
      Framebuffer555& fb,
      int32_t x,
      int32_t y,
      std::string_view cp932,
      int32_t pixel_height,
      uint16_t color555,
      bool drop_shadow = true);

 private:
  struct Impl;
  const CachedGlyph& get_or_rasterize(uint32_t codepoint, int32_t pixel_height);
  void draw_glyph(Framebuffer555& fb, int32_t gx, int32_t gy, const CachedGlyph& g, uint16_t color555);

  std::unique_ptr<Impl> impl_;
  std::vector<uint8_t> ttf_bytes_;
  std::unordered_map<uint64_t, CachedGlyph> cache_;
  bool loaded_ = false;
};

}  // namespace fm2k::render
