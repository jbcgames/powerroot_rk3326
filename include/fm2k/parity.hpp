#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "fm2k/types.hpp"
#include "fm2k/vm.hpp"

namespace fm2k {

/// Exact per-player telemetry matching tools/win_oracle/memory_map.json watches.
struct PlayerParitySnapshot {
  int32_t hp = 0;
  int32_t max_hp = 0;
  int32_t red_hp = 0;
  int32_t meter_stocks = 0;
  int32_t meter_fill = 0;
  int32_t max_meter = 0;
  int32_t combo = 0;
  uint32_t palette = 0;
  std::array<int16_t, kNumVars> vars{};

  uint32_t status = 0;
  int32_t x = 0;
  int32_t y = 0;
  int32_t vx = 0;
  int32_t vy = 0;
  int32_t ax = 0;
  int32_t ay = 0;
  uint32_t frame_idx = 0;
  uint32_t state_id = 0;
  int32_t frame_wait = 0;
  int32_t hitstop = 0;
  uint32_t facing = 0;
  std::array<int16_t, kNumVars> obj_vars{};
  uint32_t combat_flags = 0;
};

struct ParitySnapshot {
  uint64_t frame = 0;
  uint32_t rng_seed = 1;
  int32_t game_speed = 7;
  int32_t speed_pct = 85;
  int32_t vs_mode = 0;
  int32_t match_state = 0;
  int32_t round_timer_cs = 0;
  int32_t round_num = 0;
  int32_t cam_x = 0;
  int32_t cam_y = 0;
  uint32_t p1_in = 0;
  uint32_t p2_in = 0;
  uint32_t input_ring_idx = 0;
  std::array<int16_t, kNumVars> global_vars{};
  PlayerParitySnapshot p1{};
  PlayerParitySnapshot p2{};
  uint32_t fb_crc32 = 0;
};

struct ParityDiffField {
  std::string field;
  std::string expected;
  std::string actual;
};

class ParitySerializer {
 public:
  static ParitySnapshot capture(const SimState& state, uint32_t fb_crc32 = 0);
  static std::string to_json(const ParitySnapshot& snap);
  static std::vector<ParityDiffField> diff(
      const ParitySnapshot& expected,
      const ParitySnapshot& actual,
      bool check_fb_crc32 = true);
};

}  // namespace fm2k
