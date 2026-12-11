#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "fm2k/formats.hpp"
#include "fm2k/types.hpp"

namespace fm2k {

/// 11-bit FM2K input mask (normalized directions + buttons A..F + Pause).
namespace InputBit {
inline constexpr uint32_t Back = 0x001;
inline constexpr uint32_t Forward = 0x002;
inline constexpr uint32_t Up = 0x004;
inline constexpr uint32_t Down = 0x008;
inline constexpr uint32_t A = 0x010;
inline constexpr uint32_t B = 0x020;
inline constexpr uint32_t C = 0x040;
inline constexpr uint32_t D = 0x080;
inline constexpr uint32_t E = 0x100;
inline constexpr uint32_t F = 0x200;
inline constexpr uint32_t Pause = 0x400;
}  // namespace InputBit

/// Raw unflipped physical LRUD + buttons -> normalized facing mask.
inline constexpr uint32_t kRawLeft = 0x001;
inline constexpr uint32_t kRawRight = 0x002;

uint32_t normalize_input_for_facing(uint32_t raw_mask, bool facing_left);

/// 1024-tick circular input ring buffer matching DAT_004280e0 + DAT_00447ee0.
struct InputRingBuffer {
  std::array<std::array<uint32_t, kInputRingSize>, kMaxPlayerSlots> rings{};
  std::array<uint32_t, kMaxPlayerSlots> live_masks{};
  std::array<uint32_t, kMaxPlayerSlots> menu_repeat_masks{};
  std::array<uint32_t, kMaxPlayerSlots> menu_pressed_masks{};
  uint32_t head_index = 0;  // 0..1023

  void push_tick(const std::array<uint32_t, kMaxPlayerSlots>& slot_masks);
  uint32_t at(int32_t slot, uint32_t ticks_ago) const;
};

/// Native reimplementation of Horsies.dll (ParseKeyMaskString @ 0x10001290, ChrPalHook @ 0x10001420).
class HorsiesPaletteMatcher {
 public:
  explicit HorsiesPaletteMatcher(const HorsiesIni& ini = {});

  static uint32_t parse_key_mask(std::string_view spec);
  uint32_t match_palette(uint32_t input_mask) const;  // priority pl8 (7) down to pl1 (0)

 private:
  std::array<uint32_t, kMaxPalettes> masks_{};
};

/// Evaluates [COM] table commands (FUN_00410060), inline [COM] blocks (FUN_00410a50), and [DB] (0x16).
class CommandRecognizer {
 public:
  static bool match_player_commands(
      const PlayerData& player,
      const InputRingBuffer& ring,
      int32_t slot,
      int32_t start_cmd_idx,
      bool is_airborne,
      bool is_crouching,
      int32_t abs_dx_px,
      int32_t throw_range_px,
      uint16_t& out_action,
      int32_t& out_matched_cmd_idx);

  static bool match_inline_com(
      const CodeBlock& block,
      const InputRingBuffer& ring,
      int32_t slot);

  static bool eval_basic_divergence(
      const CodeBlock& block,
      uint32_t current_input,
      int32_t obj_y,
      int32_t floor_y,
      int32_t facing,
      uint8_t char_flags);
};

}  // namespace fm2k
