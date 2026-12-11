#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "fm2k/combat.hpp"
#include "fm2k/formats.hpp"
#include "fm2k/input.hpp"
#include "fm2k/types.hpp"
#include "fm2k/vm.hpp"

namespace fm2k::detail {

struct AfterimageSnapshot {
  bool active = false;
  int32_t x = 0;
  int32_t y = 0;
  uint32_t flip_and_facing = 0;  // ((block.raw[3] & 0x40) >> 6) + facing * 4
  int32_t block_index = -1;
};

struct AfterimageRuntime {
  int32_t write_idx = 0;
  int32_t countdown = 0;
  std::array<AfterimageSnapshot, kMaxAfterimages> entries{};
};

struct ColorLerpState {
  int32_t type = 0;          // 0=off, 1=linear, 2=conditional, 3=random
  std::array<int32_t, 4> start_rgba{};
  int32_t current_ticks = 0;
  std::array<int32_t, 4> target_rgba{};
  int32_t total_ticks = 0;
};

struct AiRuntimeState {
  int32_t active_cmd_one_based = 0;  // 0 = none, 1..100
  int32_t step_timer = 0;
  int32_t cooldown = 0;
  int32_t step_idx = -1;
};

struct ObjectExt {
  int32_t screen_obj_x = 0;
  int32_t screen_obj_y = 0;
  int32_t last_fa_tick = -1;
};

struct PlayerSlotExt {
  int32_t locked_opp_obj_idx = -1;     // +0xdef9
  int32_t corner_attacker_obj_idx = -1;  // +0xdefd
  int32_t corner_push_accum = 0;       // +0x4dfcc9
  int32_t turning_opp_side = 0;        // +0x4dfccd
  int32_t has_crouch_turn = 0;         // +0x4dfd67
  int32_t has_stand_turn = 0;          // +0x4dfd6b
  int32_t throw_lock_flags = 0;        // +0xdfef
  int32_t throw_snap_dx = 0;           // +0xdff7
  int32_t throw_snap_dy = 0;           // +0xdffb
  int32_t freeze_input_active = 0;     // +0xdfd7f
  uint32_t frozen_input_mask = 0;      // +0xdfd83
  int32_t wins = 0;                    // +0x4dfd3b
  int32_t ctrl_mode = 0;               // +0x4dfce5 (0=human, 1=cpu, 2=net/recording)
  int32_t cpu_guard_rate = 0;          // +0x4dfce1
  std::array<uint8_t, 6> hit_junction_window{};  // +0x4dfd11..0x4dfd16
  int32_t cached_x = 0;                 // +0x4dfcc1 (updated in StepScript L13839)
  int32_t cached_y = 0;                 // +0x4dfcc5 (updated in StepScript L13840)
  bool has_cached_pos = false;
  AiRuntimeState ai{};
};

struct SimRuntimeExt {
  const SimState* key = nullptr;
  uint64_t generation_tick = 0;
  bool in_use = false;
  bool seen_nonzero_tick = false;
  int32_t flash_counter = 0;  // 0x4701c8
  int32_t flash_target = 0;   // 0x4701c4
  int32_t pause_cooldown = 0;
  uint8_t global_flags = 0;   // DAT_004456fc (bit 0 invert/screen effect toggle)
  int32_t prev_input_head = -1;
  std::array<PlayerSlotExt, kMaxPlayerSlots> slots{};
  std::array<ColorLerpState, kMaxObjects> color_lerps{};
  std::array<AfterimageRuntime, kMaxAfterimages + 1> afterimages{};
  std::array<ObjectExt, kMaxObjects> objects{};
};

inline void clear_ext(SimRuntimeExt& ext) {
  const SimState* k = ext.key;
  ext = SimRuntimeExt{};
  ext.key = k;
  ext.in_use = (k != nullptr);
  for (auto& s : ext.slots) {
    s.locked_opp_obj_idx = -1;
    s.corner_attacker_obj_idx = -1;
  }
}

inline SimRuntimeExt& ext_for(const SimState& state) {
  static constexpr size_t kPoolSize = 16;
  static std::array<SimRuntimeExt, kPoolSize> pool{};
  static size_t next_evict = 0;

  for (auto& e : pool) {
    if (e.in_use && e.key == &state) {
      if (state.tick_count == 0 && e.seen_nonzero_tick) {
        clear_ext(e);
      } else if (state.tick_count > 0) {
        e.seen_nonzero_tick = true;
      }
      return e;
    }
  }
  for (auto& e : pool) {
    if (!e.in_use) {
      e.key = &state;
      clear_ext(e);
      e.seen_nonzero_tick = (state.tick_count > 0);
      return e;
    }
  }
  SimRuntimeExt& slot = pool[next_evict % kPoolSize];
  next_evict = (next_evict + 1) % kPoolSize;
  slot.key = &state;
  clear_ext(slot);
  slot.seen_nonzero_tick = (state.tick_count > 0);
  return slot;
}

inline const CommonBank* select_bank(const Object& obj, const MatchAssets& assets) {
  switch (obj.actor_subtype) {
    case ActorSubtype::Fighter:
    case ActorSubtype::SubObject:
    case ActorSubtype::OverlayChild:
      if (obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
        const PlayerData* p = assets.players[static_cast<size_t>(obj.owner_slot_idx)];
        return p ? &p->bank : nullptr;
      }
      return nullptr;
    case ActorSubtype::KgtHud:
      return assets.kgt ? &assets.kgt->bank : nullptr;
    case ActorSubtype::Demo:
      return assets.demo ? &assets.demo->bank : nullptr;
    case ActorSubtype::Stage:
      return assets.stage ? &assets.stage->bank : nullptr;
  }
  return nullptr;
}

inline const PlayerData* select_player(const Object& obj, const MatchAssets& assets) {
  if ((obj.actor_subtype == ActorSubtype::Fighter ||
       obj.actor_subtype == ActorSubtype::SubObject ||
       obj.actor_subtype == ActorSubtype::OverlayChild) &&
      obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
    return assets.players[static_cast<size_t>(obj.owner_slot_idx)];
  }
  return nullptr;
}

inline void reset_object_fields(Object& obj) {
  obj = Object{};
  obj.fa_block_indices.fill(-1);
  obj.fd_block_indices.fill(-1);
  obj.reaction_block_index = -1;
  obj.parent_obj_idx = -1;
}

inline void clear_object_boxes(Object& obj) {
  obj.fa_block_indices.fill(-1);
  obj.fd_block_indices.fill(-1);
}

inline void clear_object_reaction(Object& obj) {
  obj.reaction_block_index = -1;
}

inline void clear_object_branches(Object& obj) {
  if (obj.actor_subtype == ActorSubtype::Fighter ||
      obj.actor_subtype == ActorSubtype::SubObject) {
    obj.branch_targets.fill(0);
  }
}

inline uint16_t skill_start_block(const CommonBank& bank, uint32_t action_id) {
  if (action_id >= bank.skills.size()) {
    return static_cast<uint16_t>(bank.blocks.size());
  }
  return bank.skills[action_id].start_block;
}

inline int32_t skill_end_block(const CommonBank& bank, uint32_t action_id) {
  if (action_id + 1U < bank.skills.size()) {
    return static_cast<int32_t>(bank.skills[action_id + 1U].start_block);
  }
  return static_cast<int32_t>(bank.blocks.size());
}

inline void set_action(SimState& state, int32_t obj_idx, const MatchAssets& assets, uint32_t action_id) {
  if (obj_idx < 0 || obj_idx >= kMaxObjects) return;
  Object& obj = state.objects[static_cast<size_t>(obj_idx)];
  clear_object_boxes(obj);
  obj.has_rc_override = false;
  if (action_id == 0) return;
  const CommonBank* bank = select_bank(obj, assets);
  if (!bank) return;
  obj.action_id = static_cast<int32_t>(action_id);
  obj.step = static_cast<int32_t>(skill_start_block(*bank, action_id));
}

inline void change_action(SimState& state, int32_t obj_idx, const MatchAssets& assets, uint32_t action_id) {
  if (obj_idx < 0 || obj_idx >= kMaxObjects) return;
  Object& obj = state.objects[static_cast<size_t>(obj_idx)];
  if (static_cast<int32_t>(action_id) == obj.action_id) return;
  set_action(state, obj_idx, assets, action_id);
  clear_object_reaction(obj);
  clear_object_branches(obj);
  obj.step_timer = 0;
  if (obj.actor_subtype == ActorSubtype::Fighter) {
    if (obj.y.raw == obj.floor_y.raw && obj.vy.raw == 0) {
      obj.vx.raw = 0;
      obj.vy.raw = 0;
      obj.ax.raw = 0;
      obj.ay.raw = 0;
    }
    obj.call_return = 0;
    obj.loop_count = 0;
  }
}

inline void destroy_object(SimState& state, SimRuntimeExt& ext, int32_t obj_idx) {
  if (obj_idx < 0 || obj_idx >= kMaxObjects) return;
  Object& obj = state.objects[static_cast<size_t>(obj_idx)];
  for (int32_t s = 0; s < kMaxPlayerSlots; ++s) {
    auto& slot = state.players[static_cast<size_t>(s)];
    for (auto& sub_idx : slot.subobj_indices) {
      if (sub_idx == obj_idx) {
        sub_idx = -1;
      }
    }
    if (ext.slots[static_cast<size_t>(s)].locked_opp_obj_idx == obj_idx) {
      ext.slots[static_cast<size_t>(s)].locked_opp_obj_idx = -1;
    }
    if (ext.slots[static_cast<size_t>(s)].corner_attacker_obj_idx == obj_idx) {
      ext.slots[static_cast<size_t>(s)].corner_attacker_obj_idx = -1;
    }
  }
  if (obj.afterimage_slot != 0 && obj.afterimage_slot <= kMaxAfterimages) {
    state.afterimages[obj.afterimage_slot].active = false;
    state.afterimages[obj.afterimage_slot].owner_obj_idx = -1;
    ext.afterimages[obj.afterimage_slot].countdown = 0;
    ext.afterimages[obj.afterimage_slot].write_idx = 0;
    obj.afterimage_slot = 0;
  }
  ext.color_lerps[static_cast<size_t>(obj_idx)] = ColorLerpState{};
  obj.type = ObjectType::PendingDelete;
}

inline int32_t auto_turn_facing(SimState& state, SimRuntimeExt& ext, int32_t obj_idx, const MatchAssets& assets) {
  Object& obj = state.objects[static_cast<size_t>(obj_idx)];
  if (obj.owner_slot_idx < 0 || obj.owner_slot_idx >= kMaxPlayerSlots) return 0;
  const PlayerData* pd = select_player(obj, assets);
  if (pd && (pd->settings.flags & 8U) != 0U) {
    return 0;
  }
  const int32_t target_opp_side = state.players[static_cast<size_t>(obj.owner_slot_idx)].opp_side;
  if (obj.facing == target_opp_side) {
    return 0;
  }
  ext.slots[static_cast<size_t>(obj.owner_slot_idx)].turning_opp_side = target_opp_side;
  obj.facing = target_opp_side;
  return 1;
}

inline void update_nearest_opponent(
    SimState& state,
    SimRuntimeExt& ext,
    int32_t obj_idx,
    const MatchAssets& assets) {
  Object& obj = state.objects[static_cast<size_t>(obj_idx)];
  if (obj.owner_slot_idx < 0 || obj.owner_slot_idx >= kMaxPlayerSlots) return;
  const int32_t self_slot_idx = obj.owner_slot_idx;
  PlayerSlot& self_slot = state.players[static_cast<size_t>(self_slot_idx)];
  const PlayerData* pd = select_player(obj, assets);

  int32_t best_dist = 0x19000000;
  int32_t best_obj_idx = -1;
  int32_t best_x = 0;

  for (int32_t i = 0; i < kMaxObjects; ++i) {
    if (i == obj_idx) continue;
    const Object& other = state.objects[static_cast<size_t>(i)];
    if (other.type != ObjectType::ScriptActor || other.actor_subtype != ActorSubtype::Fighter) {
      continue;
    }
    if ((other.team_and_flags & 1U) != (obj.team_and_flags & 1U)) {
      continue;
    }
    if (other.owner_slot_idx < 0 || other.owner_slot_idx >= kMaxPlayerSlots) {
      continue;
    }
    const PlayerSlot& other_slot = state.players[static_cast<size_t>(other.owner_slot_idx)];
    if (!other_slot.loaded || other_slot.hp <= 0 || other_slot.vulnerable == 0) {
      continue;
    }
    if ((self_slot.team_mask & (1U << static_cast<uint32_t>(other.owner_slot_idx & 0x1f))) == 0U) {
      continue;
    }
    const int64_t diff64 = static_cast<int64_t>(obj.x.raw) - static_cast<int64_t>(other.x.raw);
    const int32_t abs_diff = static_cast<int32_t>(diff64 < 0 ? -diff64 : diff64);
    if (abs_diff < best_dist) {
      best_dist = abs_diff;
      best_obj_idx = i;
      best_x = other.x.raw;
    }
  }

  ext.slots[static_cast<size_t>(self_slot_idx)].locked_opp_obj_idx = best_obj_idx;
  self_slot.nearest_opp_slot =
      (best_obj_idx >= 0) ? state.objects[static_cast<size_t>(best_obj_idx)].owner_slot_idx : -1;

  if ((!pd || (pd->settings.flags & 8U) == 0U) && best_dist < 0x19000000) {
    const int32_t new_opp_side = (best_x <= obj.x.raw) ? 1 : 0;
    if (new_opp_side != self_slot.opp_side) {
      self_slot.opp_side = new_opp_side;
      uint32_t& ring_val =
          state.input.rings[static_cast<size_t>(self_slot_idx)][state.input.head_index % kInputRingSize];
      if ((ring_val & 3U) != 0U) {
        ring_val ^= 3U;
      }
    }
  }
}

inline int32_t find_throw_range_px(const Object& obj, const PlayerData& player) {
  for (int32_t i = 0; i < kMaxBoxesPerObject; ++i) {
    const int32_t idx = obj.fa_block_indices[static_cast<size_t>(i)];
    if (idx >= 0 && static_cast<size_t>(idx) < player.bank.blocks.size()) {
      const CodeBlock& blk = player.bank.blocks[static_cast<size_t>(idx)];
      if ((blk.raw[10] & 0x08U) != 0U) {
        return static_cast<int32_t>(blk.i16(5));
      }
    }
  }
  return 80;  // Safe default throw range if no active throw box override exists
}

// Forward declarations implemented in combat_engine.cpp & script_vm.cpp
void return_to_idle(SimState& state, SimRuntimeExt& ext, int32_t obj_idx, const MatchAssets& assets);
void update_fighter_transitions(SimState& state, SimRuntimeExt& ext, int32_t obj_idx, const MatchAssets& assets);
int32_t update_basic_movement_and_guard(SimState& state, SimRuntimeExt& ext, int32_t obj_idx, const MatchAssets& assets);
void update_cpu_ai(SimState& state, SimRuntimeExt& ext, int32_t obj_idx, const MatchAssets& assets);

}  // namespace fm2k::detail
