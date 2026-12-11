#include "fm2k/core.hpp"
#include "fm2k/formats.hpp"
#include "fm2k/render.hpp"
#include "fm2k/vm.hpp"
#include "font_renderer.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#define CHECK(cond)                                                               \
  do {                                                                            \
    if (!(cond)) {                                                                \
      std::fprintf(stderr, "CHECK FAILED (%s:%d): %s\n", __FILE__, __LINE__, #cond); \
      std::abort();                                                               \
    }                                                                             \
  } while (0)

namespace {

void test_lut_and_blend_modes() {
  fm2k::Palette256 pal{};
  pal.colors[0] = {0, 0, 0, 0};        // transparent
  pal.colors[1] = {128, 128, 128, 0};  // mid gray (16,16,16)
  pal.colors[2] = {16, 16, 16, 0};     // dark (2,2,2) -> tests black floor under negative tint
  pal.colors[3] = {248, 0, 0, 0};      // pure blue (0,0,31)

  std::array<uint16_t, fm2k::kPaletteColors> lut{};
  fm2k::SoftwareRenderer555::build_tinted_lut555(pal, {-10, -10, -10, 0}, lut);
  CHECK(lut[0] == 0x0000u);
  CHECK(lut[1] == fm2k::pack_rgb555(6, 6, 6));
  // Opaque dark pixel tinted down to (0,0,0) gets promoted to 0x0001 non-black floor!
  CHECK(lut[2] == 0x0001u);

  fm2k::SoftwareRenderer555::build_tinted_lut555(pal, {0, 0, 0, 0}, lut);
  CHECK(lut[1] == fm2k::pack_rgb555(16, 16, 16));
  CHECK(lut[3] == fm2k::pack_rgb555(0, 0, 31));

  fm2k::DecodedImage img{};
  img.width = 4;
  img.height = 4;
  img.pixels = {
      0, 1, 1, 0,
      1, 3, 3, 1,
      1, 3, 3, 1,
      0, 1, 1, 0,
  };

  fm2k::Framebuffer555 fb;
  fb.clear(fm2k::pack_rgb555(10, 10, 10));

  // Opaque blit (colorkey 0 leaves bg untouched)
  fm2k::SoftwareRenderer555::blit_sprite_555(
      fb, img, lut, 10, 10, false, false, fm2k::BlendMode::Opaque, 0);
  CHECK(fb.pixels[10 * fm2k::kCanvasWidth + 10] == fm2k::pack_rgb555(10, 10, 10));
  CHECK(fb.pixels[10 * fm2k::kCanvasWidth + 11] == fm2k::pack_rgb555(16, 16, 16));
  CHECK(fb.pixels[11 * fm2k::kCanvasWidth + 11] == fm2k::pack_rgb555(0, 0, 31));

  // Half-alpha blend at (20, 10)
  fm2k::SoftwareRenderer555::blit_sprite_555(
      fb, img, lut, 20, 10, false, false, fm2k::BlendMode::HalfAlpha, 0);
  CHECK(fb.pixels[10 * fm2k::kCanvasWidth + 21] == fm2k::pack_rgb555(13, 13, 13));

  // Additive blend at (30, 10) -> (10,10,10) + (0,0,31) saturates B to 31
  fm2k::SoftwareRenderer555::blit_sprite_555(
      fb, img, lut, 30, 10, false, false, fm2k::BlendMode::Additive, 0);
  CHECK(fb.pixels[11 * fm2k::kCanvasWidth + 31] == fm2k::pack_rgb555(10, 10, 31));

  // Subtractive blend at (40, 10) -> (10,10,10) - (16,16,16) clamps to 0
  fm2k::SoftwareRenderer555::blit_sprite_555(
      fb, img, lut, 40, 10, false, false, fm2k::BlendMode::Subtractive, 0);
  CHECK(fb.pixels[10 * fm2k::kCanvasWidth + 41] == fm2k::pack_rgb555(0, 0, 0));

  // CustomAlpha (alpha=16 -> 50/50 lerp, alpha=32 -> 100% dst)
  fm2k::SoftwareRenderer555::blit_sprite_555(
      fb, img, lut, 50, 10, false, false, fm2k::BlendMode::CustomAlpha, 32);
  CHECK(fb.pixels[10 * fm2k::kCanvasWidth + 51] == fm2k::pack_rgb555(10, 10, 10));

  // 2x2 Box blur (-10)
  fm2k::Framebuffer555 blur_fb;
  blur_fb.clear(0);
  blur_fb.pixels[0] = fm2k::pack_rgb555(28, 28, 28);
  fm2k::SoftwareRenderer555::blur_2x2_555(blur_fb, 1);
  CHECK(blur_fb.pixels[0] == fm2k::pack_rgb555(7, 7, 7));

  // RGBA8888 conversion check
  std::vector<uint8_t> rgba;
  fb.to_rgba8888(rgba);
  CHECK(rgba.size() == static_cast<size_t>(fm2k::kCanvasPixels) * 4u);
}

std::string find_font_path() {
  const char* candidates[] = {
      "BIZUDGothic-Regular.ttf",
      "/roms/ports/powerroot3/BIZUDGothic-Regular.ttf",
      "third_party/fonts/BIZUDGothic-Regular.ttf",
      "../third_party/fonts/BIZUDGothic-Regular.ttf",
      "../../third_party/fonts/BIZUDGothic-Regular.ttf",
      "/mnt/f/Laptop/Port/2d fighter maker 2nd/port_rk3326/third_party/fonts/BIZUDGothic-Regular.ttf",
  };
  for (const char* c : candidates) {
    if (std::filesystem::is_regular_file(c)) {
      return c;
    }
  }
  return {};
}

void test_font_rendering() {
  const std::string fp = find_font_path();
  CHECK(!fp.empty());

  fm2k::render::FontRenderer font;
  CHECK(font.load_ttf(fp));
  CHECK(font.has_glyph('A'));
  CHECK(font.has_glyph(0x3042));  // 'あ'
  CHECK(font.has_glyph(0x683C));  // '格'

  fm2k::Framebuffer555 fb;
  fb.clear(0);
  font.draw_text_utf8(fb, 10, 10, "Power Root 3-0", 16, fm2k::pack_rgb555(31, 31, 31), true);
  // Shift-JIS "２Ｄ格闘" in CP932
  const std::string cp932 = "\x82\x51\x82\x63\x8A\x69\x93\xAC";
  font.draw_text_cp932(fb, 10, 32, cp932, 16, fm2k::pack_rgb555(31, 31, 0), true);

  size_t non_zero = 0;
  for (uint16_t p : fb.pixels) {
    if (p != 0) ++non_zero;
  }
  CHECK(non_zero > 50);
}

std::string find_sample_dir() {
  if (const char* env = std::getenv("FM2K_SAMPLE_DIR")) {
    if (std::filesystem::is_directory(env)) return env;
  }
  const char* candidates[] = {
      "Sample Game",
      "../Sample Game",
      "../../Sample Game",
      "/mnt/f/Laptop/Port/2d fighter maker 2nd/Sample Game",
      "/roms/ports/powerroot3/data",
  };
  for (const char* c : candidates) {
    std::error_code ec;
    if (std::filesystem::is_directory(c, ec)) return c;
  }
  return {};
}

int32_t find_first_i_step(const fm2k::CommonBank& bank, uint16_t skill_idx) {
  if (static_cast<size_t>(skill_idx + 1) >= bank.skills.size()) return -1;
  const uint16_t sb = bank.skills[skill_idx].start_block;
  const uint16_t eb = bank.skills[skill_idx + 1].start_block;
  for (uint16_t s = sb; s < eb && s < bank.blocks.size(); ++s) {
    if (bank.blocks[s].opcode() == fm2k::Opcode::I) return static_cast<int32_t>(s) + 1;
  }
  return -1;
}

void test_real_composite_scene() {
  const std::string dir = find_sample_dir();
  if (dir.empty()) {
    std::printf("[SKIP] Sample Game not found; skipping composite CRC test.\n");
    return;
  }

  fm2k::PathResolver resolver(dir);
  const auto kgt = fm2k::AssetLoader::load_kgt(*resolver.resolve("Power Root 3-0.KGT"));
  const auto stg = fm2k::AssetLoader::load_stage(*resolver.resolve_asset("Canterlot_Garden", ".stage"));
  const auto p1 = fm2k::AssetLoader::load_player(*resolver.resolve_asset("Applejack", ".player"));
  const auto p2 = fm2k::AssetLoader::load_player(*resolver.resolve_asset("Twilight_Sparkle", ".player"));
  CHECK(kgt.has_value() && stg.has_value() && p1.has_value() && p2.has_value());

  fm2k::MatchAssets assets{};
  assets.kgt = &*kgt;
  assets.stage = &*stg;
  assets.players[0] = &*p1;
  assets.players[1] = &*p2;

  fm2k::SimState state{};
  state.cam_x = 320;
  state.cam_y = 480;
  state.players[0].loaded = true;
  state.players[0].hp = 440;
  state.players[0].max_hp = 515;
  state.players[0].palette_idx = 6;
  state.players[1].loaded = true;
  state.players[1].hp = 360;
  state.players[1].max_hp = 495;
  state.players[1].palette_idx = 7;

  int32_t n = 0;
  for (size_t i = 1; i + 1 < stg->bank.skills.size(); ++i) {
    const int32_t st = find_first_i_step(stg->bank, static_cast<uint16_t>(i));
    if (st < 0) continue;
    auto& o = state.objects[n++];
    o.type = fm2k::ObjectType::ScriptActor;
    o.actor_subtype = fm2k::ActorSubtype::Stage;
    o.priority = 12;
    o.img_id = -1;
    o.action_id = static_cast<int32_t>(i);
    o.step = st;
  }
  {
    auto& o = state.objects[n++];
    o.type = fm2k::ObjectType::ScriptActor;
    o.actor_subtype = fm2k::ActorSubtype::Fighter;
    o.owner_slot_idx = 0;
    o.priority = 50;
    o.img_id = -1;
    o.obj_flags = 0x40000000u;
    o.x = fm2k::Fixed16_16::from_int(520);
    o.y = fm2k::Fixed16_16{fm2k::kFloorYNormal};
    o.action_id = p1->builtin_skills.standing;
    o.step = find_first_i_step(p1->bank, p1->builtin_skills.standing);
  }
  {
    auto& o = state.objects[n++];
    o.type = fm2k::ObjectType::ScriptActor;
    o.actor_subtype = fm2k::ActorSubtype::Fighter;
    o.owner_slot_idx = 1;
    o.priority = 50;
    o.img_id = -1;
    o.obj_flags = 0x40000000u;
    o.x = fm2k::Fixed16_16::from_int(760);
    o.y = fm2k::Fixed16_16{fm2k::kFloorYNormal};
    o.facing = 1;
    o.action_id = p2->builtin_skills.standing;
    o.step = find_first_i_step(p2->bank, p2->builtin_skills.standing);
  }
  {
    auto& o = state.objects[n++];
    o.type = fm2k::ObjectType::ScriptActor;
    o.actor_subtype = fm2k::ActorSubtype::KgtHud;
    o.priority = 101;
    o.img_id = -1;
    o.action_id = 57;
    o.step = find_first_i_step(kgt->bank, 57);
  }
  {
    auto& o = state.objects[n++];
    o.type = fm2k::ObjectType::ScriptActor;
    o.actor_subtype = fm2k::ActorSubtype::KgtHud;
    o.priority = 102;
    o.img_id = -1;
    o.action_id = 67;
    o.step = find_first_i_step(kgt->bank, 67);
    o.generic_state = 10;
  }

  fm2k::SpriteCache cache(64u * 1024u * 1024u);
  fm2k::SoftwareRenderer555 renderer;
  fm2k::Framebuffer555 fb1, fb2;
  renderer.render_frame(state, assets, cache, fb1);
  renderer.render_frame(state, assets, cache, fb2);

  const uint32_t crc1 = fb1.crc32();
  const uint32_t crc2 = fb2.crc32();
  CHECK(crc1 == crc2);
  CHECK(crc1 != 0);

  size_t non_zero = 0;
  for (uint16_t p : fb1.pixels) {
    if (p != 0) ++non_zero;
  }
  CHECK(non_zero > 250000);
  std::printf("Composite Canterlot+AJ(P6)+TS(P7)+HUD CRC32=0x%08x non_zero=%zu/307200\n",
              crc1, non_zero);
}

}  // namespace

int main() {
  test_lut_and_blend_modes();
  test_font_rendering();
  test_real_composite_scene();
  std::printf("ALL fm2k_render tests PASSED!\n");
  return 0;
}
