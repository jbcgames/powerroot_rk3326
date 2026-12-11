#include <array>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "fm2k/core.hpp"
#include "fm2k/formats.hpp"
#include "fm2k/input.hpp"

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

void push_p1(fm2k::InputRingBuffer& ring, uint32_t mask, int ticks = 1) {
  for (int i = 0; i < ticks; ++i) {
    std::array<uint32_t, fm2k::kMaxPlayerSlots> arr{};
    arr[0] = mask;
    ring.push_tick(arr);
  }
}

void test_facing_and_ring_buffer() {
  using namespace fm2k;
  CHECK(normalize_input_for_facing(InputBit::Forward | InputBit::A, false) ==
        (InputBit::Forward | InputBit::A));
  CHECK(normalize_input_for_facing(kRawLeft | InputBit::Up | InputBit::B, true) ==
        (InputBit::Forward | InputBit::Up | InputBit::B));
  CHECK(normalize_input_for_facing(kRawRight | InputBit::Down, true) ==
        (InputBit::Back | InputBit::Down));

  InputRingBuffer ring;
  push_p1(ring, InputBit::Down, 1);
  CHECK(ring.menu_pressed_masks[0] == InputBit::Down);
  CHECK(ring.menu_repeat_masks[0] == InputBit::Down);

  // Hold Down for 49 more ticks (total 50): no repeat yet
  push_p1(ring, InputBit::Down, 49);
  CHECK(ring.menu_repeat_masks[0] == 0U);
  // Tick 51: initial delay (50) elapsed -> fires
  push_p1(ring, InputBit::Down, 1);
  CHECK(ring.menu_repeat_masks[0] == InputBit::Down);
  // 4 more ticks -> silent, 5th tick -> fires
  push_p1(ring, InputBit::Down, 4);
  CHECK(ring.menu_repeat_masks[0] == 0U);
  push_p1(ring, InputBit::Down, 1);
  CHECK(ring.menu_repeat_masks[0] == InputBit::Down);
  CHECK(ring.at(0, 0) == InputBit::Down);
}

void test_horsies_palette_matcher() {
  fm2k::HorsiesIni ini;
  fm2k::HorsiesPaletteMatcher matcher(ini);
  CHECK(matcher.match_palette(0U) == 0U);
  CHECK(matcher.match_palette(fm2k::InputBit::A) == 0U);
  CHECK(matcher.match_palette(fm2k::InputBit::B) == 1U);
  CHECK(matcher.match_palette(fm2k::InputBit::C) == 2U);
  CHECK(matcher.match_palette(fm2k::InputBit::D) == 3U);
  CHECK(matcher.match_palette(fm2k::InputBit::E) == 4U);
  CHECK(matcher.match_palette(fm2k::InputBit::F) == 5U);
  CHECK(matcher.match_palette(fm2k::InputBit::A | fm2k::InputBit::B) == 6U);
  CHECK(matcher.match_palette(fm2k::InputBit::B | fm2k::InputBit::C) == 7U);
  // Priority: BC (7) beats AB (6) and A/B/C when all held
  CHECK(matcher.match_palette(fm2k::InputBit::A | fm2k::InputBit::B | fm2k::InputBit::C) == 7U);
}

void test_inline_com_and_basic_div() {
  using namespace fm2k;
  // Inline [COM]: window=10, step0: Neutral(1) + Active(0x20), step1: Fwd(2) + Active(0x20)
  CodeBlock com{};
  com.raw[0] = static_cast<uint8_t>(Opcode::COM);
  com.raw[4] = 10;
  com.raw[5] = 0x01; com.raw[6] = 0x20;
  com.raw[7] = 0x02; com.raw[8] = 0x20;

  InputRingBuffer ring;
  push_p1(ring, 0U, 2);
  push_p1(ring, InputBit::Forward, 1);
  CHECK(CommandRecognizer::match_inline_com(com, ring, 0));

  // [DB]: cond=4 (Forward), invert=0
  CodeBlock db{};
  db.raw[0] = static_cast<uint8_t>(Opcode::DB);
  db.raw[1] = 0;
  db.raw[7] = 4;
  CHECK(CommandRecognizer::eval_basic_divergence(db, InputBit::Forward, 920 << 16, 920 << 16, 0, 0));
  CHECK(!CommandRecognizer::eval_basic_divergence(db, InputBit::Back, 920 << 16, 920 << 16, 0, 0));
  // invert=1
  db.raw[1] = 1;
  CHECK(CommandRecognizer::eval_basic_divergence(db, InputBit::Back, 920 << 16, 920 << 16, 0, 0));
}

void test_synthetic_modes_1_2_3() {
  using namespace fm2k;
  PlayerData player;

  // Command 0: Charge Back 10 ticks -> Forward + A
  CommandDef charge_cmd;
  charge_cmd.name = "Sonic Boom";
  charge_cmd.time_window = 20;
  charge_cmd.stand_skill = 500;
  charge_cmd.stand_far_skill = 500;
  charge_cmd.steps[0] = {0x06, static_cast<uint8_t>(0x20 | (2 << 6)), 10};  // Back charge 10
  charge_cmd.steps[1] = {0x12, 0x20, 1};                                   // Forward + A press
  player.commands.push_back(charge_cmd);

  // Command 1: Repeat A x2
  CommandDef repeat_cmd;
  repeat_cmd.name = "Rapid A";
  repeat_cmd.time_window = 30;
  repeat_cmd.stand_skill = 501;
  repeat_cmd.stand_far_skill = 501;
  repeat_cmd.steps[0] = {0x10, static_cast<uint8_t>(0x20 | (1 << 6)), 2};   // A repeat x2
  player.commands.push_back(repeat_cmd);

  InputRingBuffer ring;
  push_p1(ring, 0U, 5);
  push_p1(ring, InputBit::Back, 10);
  push_p1(ring, InputBit::Forward | InputBit::A, 1);

  uint16_t act = 0;
  int32_t matched_idx = -1;
  CHECK(CommandRecognizer::match_player_commands(player, ring, 0, 0, false, false, 100, 50, act, matched_idx));
  CHECK(act == 500 && matched_idx == 0);

  // Repeat test: press A, release A, press A
  push_p1(ring, 0U, 30);
  push_p1(ring, InputBit::A, 2);
  push_p1(ring, 0U, 2);
  push_p1(ring, InputBit::A, 1);
  CHECK(CommandRecognizer::match_player_commands(player, ring, 0, 1, false, false, 100, 50, act, matched_idx));
  CHECK(act == 501 && matched_idx == 1);
}

void test_applejack_real_commands(const std::string& sample_dir) {
  using namespace fm2k;
  PathResolver resolver(sample_dir);
  auto aj_path = resolver.resolve_asset("Applejack", ".player");
  auto hi_path = resolver.resolve("Horsies.ini");
  CHECK(aj_path.has_value());
  CHECK(hi_path.has_value());

  auto aj = AssetLoader::load_player(*aj_path);
  CHECK(aj.has_value());
  HorsiesIni hi = AssetLoader::load_horsies_ini(*hi_path);
  HorsiesPaletteMatcher pal_matcher(hi);
  CHECK(pal_matcher.match_palette(InputBit::A | InputBit::B) == 6U);
  CHECK(pal_matcher.match_palette(InputBit::B | InputBit::C) == 7U);

  uint16_t act = 0;
  int32_t matched = -1;

  // 1. 236+C -> Applebuck H (skill 218)
  {
    InputRingBuffer ring;
    push_p1(ring, 0U, 5);
    push_p1(ring, InputBit::Down, 2);
    push_p1(ring, InputBit::Down | InputBit::Forward, 2);
    push_p1(ring, InputBit::Forward, 2);
    push_p1(ring, InputBit::Forward | InputBit::C, 1);
    CHECK(CommandRecognizer::match_player_commands(*aj, ring, 0, 0, false, false, 120, 40, act, matched));
    CHECK(act == 218);

    // Negative: holding Forward|C past the 25-tick window has no rising edge -> must not match
    push_p1(ring, InputBit::Forward | InputBit::C, 26);
    CHECK(!CommandRecognizer::match_player_commands(*aj, ring, 0, 11, false, false, 120, 40, act, matched));
  }

  // 2. 236+B -> Applebuck M (skill 216)
  {
    InputRingBuffer ring;
    push_p1(ring, 0U, 5);
    push_p1(ring, InputBit::Down, 2);
    push_p1(ring, InputBit::Down | InputBit::Forward, 2);
    push_p1(ring, InputBit::Forward, 2);
    push_p1(ring, InputBit::B, 1);
    CHECK(CommandRecognizer::match_player_commands(*aj, ring, 0, 0, false, false, 120, 40, act, matched));
    CHECK(act == 216);

    // Negative: expired window (wait 30 ticks of neutral after motion -> >25)
    push_p1(ring, 0U, 30);
    CHECK(!CommandRecognizer::match_player_commands(*aj, ring, 0, 0, false, false, 120, 40, act, matched));
  }

  // 3. 6+B -> Elbow Overhead (skill 198)
  {
    InputRingBuffer ring;
    push_p1(ring, 0U, 5);
    push_p1(ring, InputBit::Forward | InputBit::B, 1);
    CHECK(CommandRecognizer::match_player_commands(*aj, ring, 0, 0, false, false, 120, 40, act, matched));
    CHECK(act == 198);

    // Negative: wrong direction (Back+B triggers Mid 186 instead of Elbow Overhead 198)
    push_p1(ring, 0U, 15);
    push_p1(ring, InputBit::Back | InputBit::B, 1);
    CHECK(CommandRecognizer::match_player_commands(*aj, ring, 0, 0, false, false, 120, 40, act, matched));
    CHECK(act == 186);
  }

  // 4. 6+E -> Grab (skill 197 close, 0/unused far)
  {
    InputRingBuffer ring;
    push_p1(ring, 0U, 5);
    push_p1(ring, InputBit::Forward | InputBit::E, 1);
    // Close (within throw range 40px) -> triggers Grab 197
    CHECK(CommandRecognizer::match_player_commands(*aj, ring, 0, 0, false, false, 30, 40, act, matched));
    CHECK(act == 197);
    // Far (outside throw range) -> Grab stand_far_skill is 0, so must NOT match Grab 197
    const bool far_ok = CommandRecognizer::match_player_commands(*aj, ring, 0, 0, false, false, 120, 40, act, matched);
    CHECK(!far_ok || act != 197);
  }
}

}  // namespace

int main() {
  test_facing_and_ring_buffer();
  test_horsies_palette_matcher();
  test_inline_com_and_basic_div();
  test_synthetic_modes_1_2_3();
  const std::string sample_dir = find_sample_dir();
  if (!sample_dir.empty()) {
    test_applejack_real_commands(sample_dir);
    std::cout << "test_input: all synthetic + Applejack [COM] tests passed.\n";
  } else {
    std::cout << "test_input: synthetic tests passed (Sample Game dir not found).\n";
  }
  return 0;
}
