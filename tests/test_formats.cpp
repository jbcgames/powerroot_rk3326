#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "fm2k/core.hpp"
#include "fm2k/formats.hpp"

namespace {

void check_impl(bool cond, const char* expr, int line) {
  if (!cond) {
    std::cerr << "CHECK FAILED at line " << line << ": " << expr << "\n";
    std::exit(1);
  }
}

#define CHECK(expr) check_impl(static_cast<bool>(expr), #expr, __LINE__)

std::string find_sample_dir() {
  namespace fs = std::filesystem;
  if (const char* env = std::getenv("FM2K_SAMPLE_DIR")) {
    if (fs::is_directory(env)) return env;
  }
  const std::vector<std::string> candidates = {
      "/mnt/f/Laptop/Port/2d fighter maker 2nd/Sample Game",
      "/roms/ports/powerroot3/data",
      "../Sample Game",
      "../../Sample Game",
  };
  for (const auto& c : candidates) {
    std::error_code ec;
    if (fs::is_directory(c, ec)) return c;
  }
  return {};
}

size_t read_linux_rss_kib() {
  std::ifstream in("/proc/self/status");
  std::string line;
  while (std::getline(in, line)) {
    if (line.rfind("VmHWM:", 0) == 0) {
      return static_cast<size_t>(std::stoull(line.substr(6)));
    }
  }
  return 0;
}

void test_synthetic_rle_and_cache() {
  // Mode 0 (3 zeros), Mode 1 (2 literals 0x11,0x22), Mode 2 (4x 0x77), Mode 3 (backref 3, dist 4)
  const std::vector<uint8_t> rle = {
      0x03,              // mode 0, cnt 3 -> 00 00 00
      0x42, 0x11, 0x22,  // mode 1, cnt 2 -> 11 22
      0x84, 0x77,        // mode 2, cnt 4 -> 77 77 77 77
      0xC3, 0x04,        // mode 3, cnt 3, dist 4 -> 77 77 77
  };
  std::vector<uint8_t> out;
  CHECK(fm2k::decode_sprite_rle(rle, 12, out));
  const std::vector<uint8_t> expected = {0, 0, 0, 0x11, 0x22, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77, 0x77};
  CHECK(out == expected);
}

void test_sample_game_52_files(const std::string& sample_dir) {
  const auto t0 = std::chrono::steady_clock::now();
  fm2k::PathResolver resolver(sample_dir);

  auto game_ini_path = resolver.resolve("game.ini");
  auto horsies_ini_path = resolver.resolve("Horsies.ini");
  CHECK(game_ini_path.has_value());
  CHECK(horsies_ini_path.has_value());

  const fm2k::GameIni gi = fm2k::AssetLoader::load_game_ini(*game_ini_path);
  CHECK(gi.game_speed == 7);
  CHECK(gi.time_limit == 99);
  CHECK(gi.stage_nb == 6);

  const fm2k::HorsiesIni hi = fm2k::AssetLoader::load_horsies_ini(*horsies_ini_path);
  CHECK(hi.pal_specs[0] == "A");
  CHECK(hi.pal_specs[6] == "AB");
  CHECK(hi.pal_specs[7] == "BC");

  auto kgt_path = resolver.resolve("Power Root 3-0.KGT");
  CHECK(kgt_path.has_value());
  auto kgt = fm2k::AssetLoader::load_kgt(*kgt_path);
  CHECK(kgt.has_value());
  CHECK(kgt->characters.size() == 16);
  CHECK(kgt->stages.size() == 26);
  CHECK(kgt->demos.size() == 9);
  CHECK(kgt->screens[6] == 5 && kgt->screens[7] == 3);

  size_t total_imgs = 0;
  size_t total_wavs = 0;
  auto count_bank = [&](const fm2k::CommonBank& bank) {
    for (const auto& img : bank.images) {
      if (img.width > 0 && img.height > 0) ++total_imgs;
    }
    for (const auto& snd : bank.sounds) {
      if (snd.byte_size > 0) ++total_wavs;
    }
  };
  count_bank(kgt->bank);

  fm2k::SpriteCache cache(16u * 1024u * 1024u);

  // Parse all 16 .player files (verifying Modeselect -> ModeSelect.player case-insensitivity)
  for (const auto& ch : kgt->characters) {
    auto ppath = resolver.resolve_asset(ch, ".player");
    CHECK(ppath.has_value());
    auto pdata = fm2k::AssetLoader::load_player(*ppath);
    CHECK(pdata.has_value());
    count_bank(pdata->bank);

    if (ch == "Applejack") {
      // Verify 8 Horsies palettes & RLE decode on img[1] (129x150)
      const auto* img = cache.get_or_decode(pdata->bank, 1);
      CHECK(img != nullptr);
      CHECK(img->width == 129 && img->height == 150);
      CHECK(img->palette_type == 0);
      CHECK(img->pixels.size() == 129u * 150u);
      CHECK(fm2k::crc32_ieee(img->pixels) != 0U);
      // Verify palette 0 vs palette 7 differ
      CHECK(pdata->bank.global_palettes[0].colors[1].r !=
            pdata->bank.global_palettes[7].colors[1].r);
    }
  }

  // Parse all 26 .stage files & verify Forest.stage WAV streaming offsets
  for (const auto& st : kgt->stages) {
    auto spath = resolver.resolve_asset(st, ".stage");
    CHECK(spath.has_value());
    auto sdata = fm2k::AssetLoader::load_stage(*spath);
    CHECK(sdata.has_value());
    count_bank(sdata->bank);

    if (st == "Forest") {
      CHECK(sdata->bank.sounds.size() >= 3);
      const auto& rain = sdata->bank.sounds[1];
      CHECK(rain.byte_size == 75412958U);
      CHECK(rain.bits_per_sample == 24);
      CHECK(rain.channels == 2);
      CHECK(rain.sample_rate == 44100U);
      CHECK(rain.loop_flag);
      CHECK(rain.data_offset > rain.byte_offset);
    } else if (st == "Canterlot_Garden") {
      const auto* img6 = cache.get_or_decode(sdata->bank, 6);
      CHECK(img6 != nullptr);
      CHECK(img6->width == 1870 && img6->height == 136);
      CHECK(img6->palette_type == 1);
      CHECK(img6->private_palette.has_value());
      CHECK(fm2k::crc32_ieee(img6->pixels) != 0U);
    }
  }

  // Parse all 9 .demo files & verify Title_Screen.demo
  for (const auto& dm : kgt->demos) {
    auto dpath = resolver.resolve_asset(dm, ".demo");
    CHECK(dpath.has_value());
    auto ddata = fm2k::AssetLoader::load_demo(*dpath);
    CHECK(ddata.has_value());
    count_bank(ddata->bank);

    if (dm == "Title_Screen") {
      CHECK(ddata->bank.magic.rfind("2DKGT2K", 0) == 0);
      const auto* img0 = cache.get_or_decode(ddata->bank, 0);
      CHECK(img0 != nullptr);
      CHECK(img0->width == 640 && img0->height == 480);
      CHECK(img0->palette_type == 1);
      CHECK(img0->private_palette.has_value());
      CHECK(fm2k::crc32_ieee(img0->pixels) != 0U);
    }
  }

  CHECK(total_imgs == 9773);
  CHECK(total_wavs == 1694);
  CHECK(cache.bytes_used() <= 16u * 1024u * 1024u);

  const auto t1 = std::chrono::steady_clock::now();
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
  const size_t rss_kib = read_linux_rss_kib();
  std::cout << "test_formats: 52/52 Sample Game files parsed OK | imgs=" << total_imgs
            << " | wavs=" << total_wavs << " | time=" << ms << "ms"
            << " | peak_rss=" << (rss_kib / 1024.0) << " MiB\n";
  if (rss_kib > 0) {
    CHECK(rss_kib < 128u * 1024u);  // Must stay well below 256 MiB RK3326 budget
  }
}

}  // namespace

int main() {
  test_synthetic_rle_and_cache();
  const std::string sample_dir = find_sample_dir();
  if (sample_dir.empty()) {
    std::cout << "test_formats: synthetic OK (Sample Game dir not found, skipping 52-file check)\n";
    return 0;
  }
  test_sample_game_52_files(sample_dir);
  return 0;
}
