#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "fm2k/audio.hpp"
#include "fm2k/combat.hpp"
#include "fm2k/core.hpp"
#include "fm2k/formats.hpp"
#include "fm2k/input.hpp"
#include "fm2k/parity.hpp"
#include "fm2k/render.hpp"
#include "fm2k/types.hpp"
#include "fm2k/vm.hpp"

namespace {

void check_impl(bool cond, const char* expr, int line) {
  if (!cond) {
    std::cerr << "CHECK FAILED at line " << line << ": " << expr << "\n";
    std::exit(1);
  }
}

#define CHECK(expr) check_impl(static_cast<bool>(expr), #expr, __LINE__)

void test_types_and_game_speed() {
  static_assert(fm2k::kCanvasWidth == 640);
  static_assert(fm2k::kCanvasHeight == 480);
  static_assert(fm2k::kMaxObjects == 1024);
  static_assert(fm2k::kNumBuckets == 128);
  static_assert(fm2k::kMaxPlayerSlots == 8);
  static_assert(fm2k::kNumVars == 16);
  static_assert(fm2k::kInputRingSize == 1024);

  constexpr auto gs7 = fm2k::GameSpeedParams::from_speed(7);
  static_assert(gs7.game_speed == 7);
  static_assert(gs7.speed_pct == 85);
  static_assert(gs7.vel_scale == 771);
  static_assert(gs7.accel_scale == 544);

  constexpr auto gs10 = fm2k::GameSpeedParams::from_speed(10);
  static_assert(gs10.speed_pct == 100);
  static_assert(gs10.vel_scale == 655);
  static_assert(gs10.accel_scale == 393);  // 0x3c0000 / 10000 = 393

  constexpr auto fx = fm2k::Fixed16_16::from_int(320);
  static_assert(fx.raw == (320 << 16));
  static_assert(fx.to_int() == 320);
}

void test_msvc6_rng() {
  fm2k::Msvc6Rng rng{1};
  const std::array<int32_t, 5> expected = {41, 18467, 6334, 26500, 19169};
  for (int32_t exp : expected) {
    const int32_t got = rng.next();
    CHECK(got == exp);
  }
  CHECK(rng.range_mod(99) >= 0 && rng.range_mod(99) < 100);
}

void test_binary_reader() {
  const std::array<uint8_t, 15> buf = {
      0x12,                                     // u8
      0xFE,                                     // i8 (-2)
      0x34, 0x12,                               // u16 (0x1234)
      0xFF, 0xFF,                               // i16 (-1)
      0x78, 0x56, 0x34, 0x12,                   // u32 (0x12345678)
      'A', 'J', '\0', 'X', 'Y',                 // fixed cstr(5)
  };
  fm2k::BinaryReader r(buf);
  CHECK(r.ok());
  CHECK(r.read_u8() == 0x12);
  CHECK(r.read_i8() == -2);
  CHECK(r.read_u16() == 0x1234);
  CHECK(r.read_i16() == -1);
  CHECK(r.read_u32() == 0x12345678U);
  CHECK(r.read_fixed_cstr(5) == "AJ");
  CHECK(r.remaining() == 0);
  CHECK(r.ok());

  (void)r.read_u8();
  CHECK(!r.ok());
}

void test_crc32() {
  const std::string vec = "123456789";
  const uint32_t crc = fm2k::crc32_ieee(
      {reinterpret_cast<const uint8_t*>(vec.data()), vec.size()});
  CHECK(crc == 0xCBF43926U);

  fm2k::Framebuffer555 fb;
  fb.clear(fm2k::pack_rgb555(31, 0, 0));
  CHECK(fb.pixels[0] == 0x7C00U);
  CHECK(fb.crc32() != 0U);
}

void test_path_resolver() {
  namespace fs = std::filesystem;
  const fs::path tmp = fs::temp_directory_path() / "fm2k_test_resolver";
  fs::remove_all(tmp);
  fs::create_directories(tmp);
  {
    std::ofstream f(tmp / "ModeSelect.player", std::ios::binary);
    f << "ok";
  }
  fm2k::PathResolver resolver(tmp.string());
  auto p = resolver.resolve_asset("Modeselect", ".player");
  CHECK(p.has_value());
  CHECK(fs::path(*p).filename() == "ModeSelect.player");
  CHECK(!resolver.resolve_asset("NoSuchFile", ".player").has_value());
  fs::remove_all(tmp);
}

void test_shift_jis() {
  const std::string raw = "\x8f\xe3\x89\x45\x82\x60";  // 上右Ａ in CP932
  const std::string utf8 = fm2k::cp932_to_utf8(raw);
  size_t cursor = 0;
  std::vector<uint32_t> cps;
  uint32_t cp = 0;
  while (fm2k::utf8_next_codepoint(utf8, cursor, cp)) {
    cps.push_back(cp);
  }
  CHECK(cps.size() == 3);
  CHECK(cps[0] == 0x4E0A);  // 上
  CHECK(cps[1] == 0x53F3);  // 右
  CHECK(cps[2] == 0xFF21);  // Ａ

  const std::string hw = "\xB1";  // half-width ｱ
  const std::string hw_u8 = fm2k::cp932_to_utf8(hw);
  cursor = 0;
  CHECK(fm2k::utf8_next_codepoint(hw_u8, cursor, cp));
  CHECK(cp == 0xFF71);
}

}  // namespace

int main() {
  test_types_and_game_speed();
  test_msvc6_rng();
  test_binary_reader();
  test_crc32();
  test_path_resolver();
  test_shift_jis();
  std::cout << "test_core: all assertions passed.\n";
  return 0;
}
