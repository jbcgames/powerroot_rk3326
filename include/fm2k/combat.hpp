#pragma once

#include <cstdint>

#include "fm2k/vm.hpp"

namespace fm2k {

class CombatEngine {
 public:
  /// Runs one complete 10ms (100 Hz) deterministic logic tick (FUN_00404cd0).
  static void step_logic_tick(
      SimState& state,
      const MatchAssets& assets,
      SoundTriggerFn on_sound = nullptr,
      void* sound_user = nullptr);

  /// Individual sub-phases exposed for deterministic unit & parity testing.
  static void process_throw_boxes(SimState& state, const MatchAssets& assets);
  static void process_attack_collision(SimState& state, const MatchAssets& assets);
  static void process_physics_and_pushbox(SimState& state, const MatchAssets& assets);
  static void check_landing_and_cancel(SimState& state, const MatchAssets& assets);
  static void update_camera(SimState& state);

  static int32_t apply_hp_delta(PlayerSlot& slot, const PlayerData& player, int32_t delta);
  static void apply_sp_delta(PlayerSlot& slot, const PlayerData& player, int32_t delta);
};

}  // namespace fm2k
