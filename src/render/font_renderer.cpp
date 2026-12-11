#include "font_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include "fm2k/core.hpp"

namespace fm2k::render {

struct FontRenderer::Impl {
  stbtt_fontinfo info{};
  int ascent = 0;
  int descent = 0;
  int line_gap = 0;
};

FontRenderer::FontRenderer() : impl_(std::make_unique<Impl>()) {}
FontRenderer::~FontRenderer() = default;

bool FontRenderer::load_ttf(const std::string& ttf_path) {
  loaded_ = false;
  cache_.clear();
  ttf_bytes_.clear();

  std::FILE* fp = std::fopen(ttf_path.c_str(), "rb");
  if (!fp) {
    return false;
  }
  std::fseek(fp, 0, SEEK_END);
  const long sz = std::ftell(fp);
  std::fseek(fp, 0, SEEK_SET);
  if (sz <= 0) {
    std::fclose(fp);
    return false;
  }
  ttf_bytes_.resize(static_cast<size_t>(sz));
  const size_t got = std::fread(ttf_bytes_.data(), 1, ttf_bytes_.size(), fp);
  std::fclose(fp);
  if (got != ttf_bytes_.size()) {
    ttf_bytes_.clear();
    return false;
  }

  const int offset = stbtt_GetFontOffsetForIndex(ttf_bytes_.data(), 0);
  if (!stbtt_InitFont(&impl_->info, ttf_bytes_.data(), offset)) {
    ttf_bytes_.clear();
    return false;
  }
  stbtt_GetFontVMetrics(&impl_->info, &impl_->ascent, &impl_->descent, &impl_->line_gap);
  loaded_ = true;
  return true;
}

bool FontRenderer::has_glyph(uint32_t codepoint) const {
  if (!loaded_) {
    return false;
  }
  return stbtt_FindGlyphIndex(&impl_->info, static_cast<int>(codepoint)) != 0;
}

const CachedGlyph& FontRenderer::get_or_rasterize(uint32_t codepoint, int32_t pixel_height) {
  const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(pixel_height)) << 32) | codepoint;
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    return it->second;
  }

  CachedGlyph g{};
  const float scale = stbtt_ScaleForPixelHeight(&impl_->info, static_cast<float>(pixel_height));
  int adv = 0;
  int lsb = 0;
  stbtt_GetCodepointHMetrics(&impl_->info, static_cast<int>(codepoint), &adv, &lsb);
  g.advance = static_cast<int32_t>(std::lrintf(static_cast<float>(adv) * scale));

  int w = 0, h = 0, xoff = 0, yoff = 0;
  unsigned char* bmp = stbtt_GetCodepointBitmap(
      &impl_->info, 0.0f, scale, static_cast<int>(codepoint), &w, &h, &xoff, &yoff);
  if (bmp && w > 0 && h > 0) {
    g.width = w;
    g.height = h;
    g.xoff = xoff;
    g.yoff = yoff;
    g.alpha.assign(bmp, bmp + static_cast<size_t>(w) * static_cast<size_t>(h));
  }
  if (bmp) {
    stbtt_FreeBitmap(bmp, nullptr);
  }

  return cache_.emplace(key, std::move(g)).first->second;
}

void FontRenderer::draw_glyph(Framebuffer555& fb, int32_t gx, int32_t gy,
                              const CachedGlyph& g, uint16_t color555) {
  if (g.width <= 0 || g.height <= 0 || g.alpha.empty()) {
    return;
  }
  const int32_t sr = (color555 >> 10) & 0x1F;
  const int32_t sg = (color555 >> 5) & 0x1F;
  const int32_t sb = color555 & 0x1F;

  const int32_t x0 = std::max<int32_t>(0, gx);
  const int32_t y0 = std::max<int32_t>(0, gy);
  const int32_t x1 = std::min<int32_t>(kCanvasWidth, gx + g.width);
  const int32_t y1 = std::min<int32_t>(kCanvasHeight, gy + g.height);

  for (int32_t py = y0; py < y1; ++py) {
    const uint8_t* a_row = g.alpha.data() + static_cast<size_t>(py - gy) * static_cast<size_t>(g.width);
    uint16_t* dst_row = fb.pixels.data() + static_cast<size_t>(py) * kCanvasWidth;
    for (int32_t px = x0; px < x1; ++px) {
      const uint8_t a = a_row[px - gx];
      if (a < 16) {
        continue;
      }
      if (a >= 240) {
        dst_row[px] = color555;
        continue;
      }
      const uint16_t dst = dst_row[px];
      const int32_t dr = (dst >> 10) & 0x1F;
      const int32_t dg = (dst >> 5) & 0x1F;
      const int32_t db = dst & 0x1F;
      const int32_t inv = 255 - a;
      const uint8_t r = static_cast<uint8_t>((sr * a + dr * inv) / 255);
      const uint8_t g5 = static_cast<uint8_t>((sg * a + dg * inv) / 255);
      const uint8_t b = static_cast<uint8_t>((sb * a + db * inv) / 255);
      dst_row[px] = pack_rgb555(r, g5, b);
    }
  }
}

void FontRenderer::draw_text_utf8(
    Framebuffer555& fb,
    int32_t x,
    int32_t y,
    std::string_view utf8,
    int32_t pixel_height,
    uint16_t color555,
    bool drop_shadow) {
  if (!loaded_ || pixel_height <= 0 || utf8.empty()) {
    return;
  }
  const float scale = stbtt_ScaleForPixelHeight(&impl_->info, static_cast<float>(pixel_height));
  const int32_t baseline = y + static_cast<int32_t>(std::lrintf(static_cast<float>(impl_->ascent) * scale));

  size_t cursor = 0;
  int32_t pen_x = x;
  uint32_t cp = 0;
  while (utf8_next_codepoint(utf8, cursor, cp)) {
    if (cp == '\n') {
      continue;
    }
    const CachedGlyph& g = get_or_rasterize(cp, pixel_height);
    const int32_t gx = pen_x + g.xoff;
    const int32_t gy = baseline + g.yoff;
    if (drop_shadow) {
      draw_glyph(fb, gx + 1, gy + 1, g, pack_rgb555(0, 0, 1));
    }
    draw_glyph(fb, gx, gy, g, color555);
    pen_x += g.advance;
  }
}

void FontRenderer::draw_text_cp932(
    Framebuffer555& fb,
    int32_t x,
    int32_t y,
    std::string_view cp932,
    int32_t pixel_height,
    uint16_t color555,
    bool drop_shadow) {
  draw_text_utf8(fb, x, y, cp932_to_utf8(cp932), pixel_height, color555, drop_shadow);
}

}  // namespace fm2k::render
