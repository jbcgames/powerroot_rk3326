#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "fm2k/parity.hpp"

namespace fm2k::parity_io {

struct KeyBindingMap {
  // 11 virtual-key codes per player: Left, Right, Up, Down, A, B, C, D, E, F, Pause
  std::array<uint8_t, 11> p1_vks{0x25, 0x27, 0x26, 0x28, 0x42, 0x43, 0x5A, 0x41, 0x51, 0x57, 0x0D};
  std::array<uint8_t, 11> p2_vks{0x41, 0x44, 0x57, 0x53, 0x4A, 0x4B, 0x4C, 0x4D, 0xBC, 0xBE, 0x0D};
};

/// Loads P1/P2 VK bindings from Sample Game/game.ini (CP932), falling back to defaults.
KeyBindingMap load_key_bindings(const std::string& game_ini_path);

struct RecFrameRaw {
  uint32_t p1_raw = 0;  // kRawLeft=1, kRawRight=2, Up=4, Down=8, A..Pause=0x10..0x400
  uint32_t p2_raw = 0;
};

struct RecSchedule {
  std::vector<RecFrameRaw> frames;

  RecFrameRaw at(uint64_t frame_idx) const {
    if (frame_idx < frames.size()) return frames[static_cast<size_t>(frame_idx)];
    return RecFrameRaw{};
  }
};

/// Parses a .rec script (supporting both resolved VK_0xNN and symbolic P1_*/P2_* tokens).
std::optional<RecSchedule> load_rec_file(const std::string& rec_path, const KeyBindingMap& keys);

struct MatchStartMetadata {
  uint64_t frame = 0;
  uint64_t match_enter_frame = 0;
  uint32_t rng_seed = 1;
  int32_t game_speed = 7;
  int32_t vs_mode = 1;
  int32_t match_state = 3000;
  int32_t match_phase = 1;
  int32_t round_num = 1;
  int32_t round_timer_cs = 9899;
  std::string p1_char;
  int32_t p1_char_id = 0;
  uint32_t p1_palette = 0;
  int32_t p1_hp = 0;
  int32_t p1_x = 0;
  int32_t p1_y = 0;
  uint32_t p1_facing = 0;
  uint32_t p1_state_id = 1;
  std::string p2_char;
  int32_t p2_char_id = 1;
  uint32_t p2_palette = 0;
  int32_t p2_hp = 0;
  int32_t p2_x = 0;
  int32_t p2_y = 0;
  uint32_t p2_facing = 1;
  uint32_t p2_state_id = 1;
  std::string stage;
  int32_t stage_id = 0;
  int32_t cam_x = 0;
  int32_t cam_y = 0;
};

std::optional<MatchStartMetadata> load_match_start_json(const std::string& path);

/// Parses a single golden .trace.jsonl line into ParitySnapshot.
bool parse_trace_json_line(std::string_view line, ParitySnapshot& out_snap);

/// Loads all lines from a golden .trace.jsonl file.
std::optional<std::vector<ParitySnapshot>> load_trace_jsonl(const std::string& path);

}  // namespace fm2k::parity_io
