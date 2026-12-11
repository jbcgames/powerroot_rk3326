#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "fm2k/core.hpp"
#include "fm2k/formats.hpp"
#include "fm2k/input.hpp"
#include "fm2k/types.hpp"

namespace fm2k {

enum class ObjectType : int32_t {
  Free = 0,
  PendingDelete = 1,
  Boot = 2,
  CamFx = 3,
  ScriptActor = 4,
  Spark = 5,
  Timer = 6,
  Combo = 7,
  RoundBanner = 8,
  CharSelect = 10,
  Title = 12,
  Continue = 13,
  MatchReferee = 14,
  HudSpawner = 15,
};

enum class ActorSubtype : int32_t {
  Fighter = 0,
  SubObject = 1,
  KgtHud = 2,
  Demo = 3,
  Stage = 4,
  OverlayChild = 5,
};

namespace detail {
template <size_t N>
constexpr std::array<int32_t, N> filled_neg1() {
  std::array<int32_t, N> a{};
  a.fill(-1);
  return a;
}
}  // namespace detail

struct Object {
  ObjectType type = ObjectType::Free;
  int32_t priority = 0;               // 0..127
  Fixed16_16 x{};
  Fixed16_16 y{};
  int32_t img_id = -1;                // -1 = script [I] sprite
  uint32_t team_and_flags = 0;        // bit 0 = team side
  Fixed16_16 vx{};
  Fixed16_16 vy{};
  Fixed16_16 ax{};
  Fixed16_16 ay{};
  uint32_t obj_flags = 0;             // 0x20000000 attach, 0x40000000 cam-rel, 0x80000000 shadow
  int32_t step = 0;
  int32_t action_id = 0;
  int32_t prev_action_id = -1;
  uint32_t pending_action = 0;
  int32_t step_timer = 0;
  int32_t hitstop = 0;                // -1 = infinite freeze, >0 = 1/tick
  std::array<int32_t, 4> tint_rgba{}; // r, g, b (-31..+31), alpha (0..32)
  int32_t blend_mode = 0;             // 0..4
  Fixed16_16 floor_y{kFloorYNormal};
  int32_t facing = 0;                 // 0 = right, 1 = left
  uint32_t team_slot_id = 0;
  std::array<uint32_t, 6> branch_targets{};  // on_land, on_hit, on_rel, on_wall, on_throw, on_guard
  uint8_t loop_count = 0;
  uint32_t loop_target = 0;
  uint32_t loop_return = 0;
  uint32_t call_return = 0;
  std::array<int32_t, kMaxBoxesPerObject> fa_block_indices = detail::filled_neg1<kMaxBoxesPerObject>();
  std::array<int32_t, kMaxBoxesPerObject> fd_block_indices = detail::filled_neg1<kMaxBoxesPerObject>();
  int32_t reaction_block_index = -1;
  int16_t parent_offset_x = 0;
  int16_t parent_offset_y = 0;
  std::array<int16_t, kNumVars> local_vars{};
  uint8_t afterimage_slot = 0;        // 1..100 (0 = disabled)
  int32_t generic_state = 0;
  int32_t owner_slot_idx = 0;
  ActorSubtype actor_subtype = ActorSubtype::Fighter;
  uint32_t combat_flags = 0;          // 0..1 posture, 2..3 state, bit 4 hit connected
  int32_t parent_obj_idx = -1;
  bool has_rc_override = false;
  CodeBlock rc_override_block{};
};

struct PlayerSlot {
  bool loaded = false;
  int32_t char_id = -1;
  int32_t main_obj_idx = -1;
  int32_t combo = 0;
  int32_t hp = 0;
  int32_t max_hp = 0;
  int32_t red_hp = 0;
  int32_t sp_bars = 0;
  int32_t sp_max_bars = 0;
  int32_t sp_sub = 0;
  int32_t sp_max_sub = 0;
  int32_t damage_trail = 0;
  int32_t trail_wait = 0;
  uint32_t hit_flags = 0;
  int32_t hit_cnt = 0;
  int32_t opp_side = 0;
  int32_t last_com = 0;
  bool is_cpu = false;
  int32_t ai_level = 0;
  int32_t nearest_opp_slot = -1;
  int32_t hit_confirm_state = 0;
  std::array<uint8_t, 6> cancel_window{};
  std::array<int16_t, kNumVars> slot_vars{};
  uint32_t team_mask = 0;
  std::array<int32_t, kMaxSubObjects> subobj_indices = detail::filled_neg1<kMaxSubObjects>();
  int32_t round_end_pose = 0;
  uint32_t palette_idx = 0;           // 0..7 (Horsies.dll)
  int32_t vulnerable = 0;
};

struct AfterimageTrail {
  bool active = false;
  int32_t owner_obj_idx = -1;
  uint8_t num = 0;
  uint8_t time = 0;
  uint8_t color_opt = 0;
  uint8_t fade_type = 0;
  std::array<int8_t, 4> rgba{};
};

struct ShakeState {
  int32_t type = 0;
  int32_t amplitude = 0;
  int32_t duration = 0;
  int32_t total_duration = 0;
  int32_t current_offset = 0;
};

struct SimState {
  uint64_t tick_count = 0;
  Msvc6Rng rng{};
  GameSpeedParams speed{};
  GameMode mode = GameMode::VsSingle;
  ScreenId screen_id = ScreenId::TitleDemo;
  MatchPhase match_phase = MatchPhase::IntroLocked;
  int32_t round_num = 0;
  int32_t target_rounds = 2;
  int32_t round_timer_cs = 9899;      // 99*100 - 1, -1 = infinite
  bool paused = false;
  int32_t cam_x = 320;
  int32_t cam_y = 0;
  std::array<int16_t, kNumVars> global_vars{};
  InputRingBuffer input{};
  std::array<Object, kMaxObjects> objects{};
  std::array<PlayerSlot, kMaxPlayerSlots> players{};
  std::array<AfterimageTrail, kMaxAfterimages + 1> afterimages{};
  std::array<ShakeState, 2> shake{};  // 0=X, 1=Y
  std::vector<int32_t> sorted_render_order;
};

struct MatchAssets {
  const KgtData* kgt = nullptr;
  std::array<const PlayerData*, kMaxPlayerSlots> players{};
  const StageData* stage = nullptr;
  const DemoData* demo = nullptr;
};

/// Sound trigger callback invoked when VM executes [S] (0x03).
using SoundTriggerFn = void (*)(void* user, ActorSubtype subtype, int32_t slot, uint16_t sound_idx);

class ScriptVM {
 public:
  static int32_t alloc_object(SimState& state);
  static void rebuild_render_order(SimState& state);
  static bool step_object(
      SimState& state,
      int32_t obj_idx,
      const MatchAssets& assets,
      SoundTriggerFn on_sound = nullptr,
      void* sound_user = nullptr);
};

}  // namespace fm2k
