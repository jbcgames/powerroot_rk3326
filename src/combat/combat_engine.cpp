#include "../vm/vm_internal.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace fm2k {

namespace {

struct WorldBox {
  int32_t cx = 0;
  int32_t cy = 0;
  int32_t hw = 0;
  int32_t hh = 0;
};

int32_t trunc_div16(int32_t raw) {
  return raw / 0x10000;
}

WorldBox make_world_box(const Object& obj, const CodeBlock& blk) {
  const int32_t ox = trunc_div16(obj.x.raw);
  const int32_t oy = trunc_div16(obj.y.raw);
  const int32_t dx = static_cast<int32_t>(blk.i16(1));
  const int32_t dy = static_cast<int32_t>(blk.i16(3));
  WorldBox b;
  b.cx = (obj.facing == 0) ? (ox + dx) : (ox - dx);
  b.cy = oy + dy;
  b.hw = static_cast<int32_t>(blk.i16(5));
  b.hh = static_cast<int32_t>(blk.i16(7));
  return b;
}

bool boxes_overlap(const WorldBox& a, const WorldBox& b) {
  return (b.cx - b.hw < a.cx + a.hw) && (a.cx - a.hw < b.cx + b.hw) &&
         (b.cy - b.hh < a.cy + a.hh) && (a.cy - a.hh < b.cy + b.hh);
}

void compute_spark_midpoint(const WorldBox& a, const WorldBox& b, int32_t& out_x_fp, int32_t& out_y_fp) {
  const int32_t left = std::max(a.cx - a.hw, b.cx - b.hw);
  const int32_t right = std::min(a.cx + a.hw, b.cx + b.hw);
  const int32_t top = std::max(a.cy - a.hh, b.cy - b.hh);
  const int32_t bottom = std::min(a.cy + a.hh, b.cy + b.hh);
  out_x_fp = ((left + right) / 2) * 0x10000;
  out_y_fp = ((top + bottom) / 2) * 0x10000;
}

void spawn_spark(
    SimState& state,
    int32_t owner_slot_idx,
    uint32_t team_and_flags,
    int32_t facing,
    uint16_t skill_id,
    const CommonBank& bank,
    int32_t x_fp,
    int32_t y_fp) {
  if (skill_id == 0U) return;
  const int32_t idx = ScriptVM::alloc_object(state);
  Object& sp = state.objects[static_cast<size_t>(idx)];
  sp.type = ObjectType::ScriptActor;
  sp.priority = 93;
  sp.x.raw = x_fp;
  sp.y.raw = y_fp;
  sp.team_and_flags = team_and_flags;
  sp.facing = facing;
  sp.owner_slot_idx = owner_slot_idx;
  sp.actor_subtype = ActorSubtype::SubObject;
  sp.action_id = static_cast<int32_t>(skill_id);
  sp.step = static_cast<int32_t>(detail::skill_start_block(bank, skill_id));
  sp.obj_flags |= 0x40000000U;
}

void step_shake_channel(ShakeState& sh, uint8_t global_flags, Msvc6Rng& rng) {
  if (sh.duration == 0) return;
  sh.duration -= 1;
  if (sh.duration == 0) {
    sh.current_offset = 0;
    return;
  }
  const int32_t denom = (sh.total_duration > 0) ? sh.total_duration : 1;
  const int32_t pct = (sh.duration * 100) / denom;
  int32_t off = 0;
  switch (sh.type) {
    case 1:
      off = (sh.amplitude * pct) / 100;
      break;
    case 2:
      off = ((100 - pct) * sh.amplitude) / 100;
      break;
    case 3:
      off = sh.amplitude;
      break;
    case 4:
      if (sh.amplitude != 0) {
        off = rng.next() % sh.amplitude;
      }
      break;
    default:
      break;
  }
  sh.current_offset = ((global_flags & 1U) != 0U) ? -off : off;
}

uint16_t match_combo_or_command_for_slot(
    SimState& state,
    detail::SimRuntimeExt& ext,
    int32_t obj_idx,
    const PlayerData& player,
    int32_t start_cmd_idx) {
  const Object& obj = state.objects[static_cast<size_t>(obj_idx)];
  const int32_t s = obj.owner_slot_idx;
  if (s < 0 || s >= kMaxPlayerSlots) return 0U;

  int32_t abs_dx_px = 0;
  const int32_t opp_idx = ext.slots[static_cast<size_t>(s)].locked_opp_obj_idx;
  if (opp_idx >= 0 && opp_idx < kMaxObjects) {
    const int64_t diff = static_cast<int64_t>(obj.x.raw) -
                         static_cast<int64_t>(state.objects[static_cast<size_t>(opp_idx)].x.raw);
    abs_dx_px = trunc_div16(static_cast<int32_t>(diff < 0 ? -diff : diff));
  }
  const bool airborne = (obj.y.raw < obj.floor_y.raw);
  const bool crouching = ((obj.combat_flags & 3U) == 1U);
  const int32_t throw_range_px = detail::find_throw_range_px(obj, player);

  uint16_t out_action = 0;
  int32_t out_cmd = -1;
  if (CommandRecognizer::match_player_commands(
          player,
          state.input,
          s,
          start_cmd_idx,
          airborne,
          crouching,
          abs_dx_px,
          throw_range_px,
          out_action,
          out_cmd)) {
    return out_action;
  }
  return 0U;
}

}  // namespace

namespace detail {

void update_cpu_ai(SimState& state, SimRuntimeExt& ext, int32_t obj_idx, const MatchAssets& assets) {
  Object& obj = state.objects[static_cast<size_t>(obj_idx)];
  const int32_t s = obj.owner_slot_idx;
  if (s < 0 || s >= kMaxPlayerSlots) return;
  PlayerSlot& slot = state.players[static_cast<size_t>(s)];
  PlayerSlotExt& s_ext = ext.slots[static_cast<size_t>(s)];

  if (!slot.is_cpu && s_ext.ctrl_mode == 0) return;

  const PlayerData* pd = assets.players[static_cast<size_t>(s)];
  if (!pd) return;

  int32_t opp_idx = s_ext.locked_opp_obj_idx;
  auto valid_fighter = [&](int32_t idx) -> bool {
    if (idx < 0 || idx >= kMaxObjects) return false;
    const Object& cand = state.objects[static_cast<size_t>(idx)];
    return cand.type == ObjectType::ScriptActor && cand.actor_subtype == ActorSubtype::Fighter;
  };
  if (!valid_fighter(opp_idx) && slot.is_cpu) {
    int32_t best_dx = 0x7fffffff;
    int32_t found = -1;
    for (int32_t os = 0; os < kMaxPlayerSlots; ++os) {
      if (os == s) continue;
      const PlayerSlot& oslot = state.players[static_cast<size_t>(os)];
      if (!oslot.loaded || oslot.hp <= 0 || !valid_fighter(oslot.main_obj_idx)) continue;
      const Object& cand = state.objects[static_cast<size_t>(oslot.main_obj_idx)];
      const int64_t diff = static_cast<int64_t>(obj.x.raw) - static_cast<int64_t>(cand.x.raw);
      const int32_t adx = static_cast<int32_t>(diff < 0 ? -diff : diff);
      if (adx < best_dx) {
        best_dx = adx;
        found = oslot.main_obj_idx;
      }
    }
    if (found >= 0) {
      opp_idx = found;
      s_ext.locked_opp_obj_idx = found;
    }
  }
  uint32_t& current_ring =
      state.input.rings[static_cast<size_t>(s)][state.input.head_index % kInputRingSize];
  if (opp_idx < 0 || opp_idx >= kMaxObjects) {
    current_ring = 0U;
    return;
  }

  const Object& opp = state.objects[static_cast<size_t>(opp_idx)];
  if (state.match_phase != MatchPhase::FightActive) {
    current_ring = 0U;
    return;
  }

  const int32_t raw_lvl =
      (s_ext.cpu_guard_rate > 0)
          ? s_ext.cpu_guard_rate
          : (slot.is_cpu ? (slot.ai_level > 0 ? slot.ai_level : 60) : 0);
  if (raw_lvl <= 0) {
    current_ring = 0U;
    return;
  }
  const int32_t lvl = std::min<int32_t>(99, raw_lvl);

  current_ring = 0U;
  if (s_ext.ai.active_cmd_one_based == 0) {
    s_ext.ai.cooldown -= 1;
    if (s_ext.ai.cooldown > 0) return;
    s_ext.ai.cooldown = (state.rng.next() % (101 - lvl)) - lvl + 50;

    const int64_t dx64 = static_cast<int64_t>(obj.x.raw) - static_cast<int64_t>(opp.x.raw);
    const int32_t abs_dx_px = trunc_div16(static_cast<int32_t>(dx64 < 0 ? -dx64 : dx64));
    for (size_t i = 0; i < pd->cpu_commands.size() && i < 100; ++i) {
      const CpuCommandDef& cc = pd->cpu_commands[i];
      if ((state.rng.next() % 100) < static_cast<int32_t>(cc.probability) &&
          static_cast<int32_t>(cc.close_dist) <= abs_dx_px &&
          abs_dx_px <= static_cast<int32_t>(cc.far_dist)) {
        const bool self_air_ok = ((cc.air_flags & 1U) == 0U)
                                     ? (obj.y.raw >= obj.floor_y.raw)
                                     : (obj.y.raw != obj.floor_y.raw);
        const bool opp_air_ok = ((cc.air_flags & 2U) == 0U)
                                    ? (opp.y.raw >= opp.floor_y.raw)
                                    : (opp.y.raw != opp.floor_y.raw);
        if (self_air_ok && opp_air_ok) {
          s_ext.ai.active_cmd_one_based = static_cast<int32_t>(i + 1);
          s_ext.ai.step_timer = 0;
          s_ext.ai.step_idx = -1;
        }
      }
    }
  }

  if (s_ext.ai.active_cmd_one_based != 0) {
    const size_t cmd_zero = static_cast<size_t>(s_ext.ai.active_cmd_one_based - 1);
    if (cmd_zero >= pd->cpu_commands.size()) {
      s_ext.ai.active_cmd_one_based = 0;
      return;
    }
    const CpuCommandDef& cc = pd->cpu_commands[cmd_zero];
    s_ext.ai.step_timer -= 1;
    if (s_ext.ai.step_timer < 0) {
      s_ext.ai.step_idx += 1;
      if (s_ext.ai.step_idx > 9 ||
          (cc.steps[static_cast<size_t>(s_ext.ai.step_idx)].active_flag & 0x20U) == 0U) {
        s_ext.ai.active_cmd_one_based = 0;
        return;
      }
      s_ext.ai.step_timer =
          (state.rng.next() % (101 - lvl)) +
          static_cast<int32_t>(cc.steps[static_cast<size_t>(s_ext.ai.step_idx)].amount);
    }
    if (s_ext.ai.active_cmd_one_based != 0 && s_ext.ai.step_idx >= 0 && s_ext.ai.step_idx < 10) {
      const uint8_t dir = cc.steps[static_cast<size_t>(s_ext.ai.step_idx)].direction_flag & 0x0fU;
      const bool swap_fb = ((pd->settings.flags & 8U) != 0U) && (opp.x.raw <= obj.x.raw);
      static constexpr std::array<uint32_t, 16> kDirBitsNormal = {
          0U, 0U, 2U, 10U, 8U, 9U, 1U, 5U, 4U, 6U, 1U, 4U, 2U, 8U, 0U, 0U};
      static constexpr std::array<uint32_t, 16> kDirBitsSwapped = {
          0U, 0U, 1U, 9U, 8U, 10U, 2U, 6U, 4U, 5U, 2U, 4U, 1U, 8U, 0U, 0U};
      const auto& dir_bits = swap_fb ? kDirBitsSwapped : kDirBitsNormal;
      const uint32_t base_dir = dir_bits[dir];
      const uint16_t cmd_id = cc.steps[static_cast<size_t>(s_ext.ai.step_idx)].command_index;
      if (cmd_id == 0U || cmd_id > pd->commands.size()) {
        current_ring = base_dir;
      } else {
        const CommandDef& linked = pd->commands[static_cast<size_t>(cmd_id - 1U)];
        uint32_t rp = state.input.head_index % kInputRingSize;
        auto push_back = [&](uint32_t val) {
          state.input.rings[static_cast<size_t>(s)][rp] = val;
          rp = (rp + static_cast<uint32_t>(kInputRingSize - 1U)) % kInputRingSize;
        };
        for (int32_t k = 9; k >= 0; --k) {
          const CommandStepDef& st = linked.steps[static_cast<size_t>(k)];
          if ((st.flags2 & 0x20U) == 0U) continue;
          const uint32_t btn = (static_cast<uint32_t>(st.flags2 & 0x03U) << 8U) |
                               static_cast<uint32_t>(st.flags1 & 0xf0U);
          const uint32_t v = dir_bits[st.flags1 & 0x0fU] | btn | base_dir;
          const uint8_t mode = (st.flags2 >> 6) & 0x03U;
          uint32_t amt = static_cast<uint32_t>(st.amount);
          switch (mode) {
            case 0:
              push_back(v);
              break;
            case 1:
              for (uint32_t rep = 0; rep < amt; ++rep) {
                push_back(0U);
                push_back(v);
              }
              break;
            case 2:
              for (uint32_t rep = 0; rep < amt; ++rep) {
                push_back(v);
              }
              break;
            case 3:
              for (uint32_t rep = 0; rep < amt; ++rep) {
                push_back(v | 2U);
                push_back(v | 8U);
                push_back(v | 1U);
                push_back(v | 4U);
              }
              break;
            default:
              break;
          }
        }
      }
    }
  }
}

int32_t update_basic_movement_and_guard(
    SimState& state,
    SimRuntimeExt& ext,
    int32_t obj_idx,
    const MatchAssets& assets) {
  if (obj_idx < 0 || obj_idx >= kMaxObjects) return 0;
  Object& obj = state.objects[static_cast<size_t>(obj_idx)];
  const int32_t s = obj.owner_slot_idx;
  if (s < 0 || s >= kMaxPlayerSlots) return 0;
  const PlayerData* pd = assets.players[static_cast<size_t>(s)];
  if (!pd) return 0;
  PlayerSlot& slot = state.players[static_cast<size_t>(s)];
  const auto& bi = pd->builtin_skills;
  const uint32_t inp = state.input.at(s, 0);
  const uint32_t posture = obj.combat_flags & 3U;
  const uint8_t pflags = pd->settings.flags;
  const bool no_auto_turn = (pflags & 8U) != 0U;
  const uint32_t guard_btn_mask = 1U << static_cast<uint32_t>((pd->settings.guard_button + 4U) & 0x1fU);
  auto skill_has_body = [&](uint16_t skill_id) -> bool {
    return skill_id != 0U &&
           skill_end_block(pd->bank, skill_id) >
               static_cast<int32_t>(skill_start_block(pd->bank, skill_id)) + 1;
  };

  if (posture == 1U) {
    if (!no_auto_turn && auto_turn_facing(state, ext, obj_idx, assets) != 0 &&
        skill_has_body(bi.turn_crouching)) {
      change_action(state, obj_idx, assets, bi.turn_crouching);
    }
    if (obj.y.raw < obj.floor_y.raw) {
      obj.combat_flags = (obj.combat_flags & ~1U) | 2U;
      change_action(state, obj_idx, assets, bi.falling);
      return 0;
    }
    if ((inp & InputBit::Down) == 0U) {
      obj.combat_flags &= ~3U;
      change_action(state, obj_idx, assets, bi.stand_from_crouch);
      return 0;
    }
    if ((inp & InputBit::Forward) != 0U && skill_has_body(bi.crouch_advance)) {
      change_action(state, obj_idx, assets, bi.crouch_advance);
      if (no_auto_turn) obj.facing = 0;
      return 0;
    }
    if ((inp & InputBit::Back) != 0U && skill_has_body(bi.crouch_retreat)) {
      if (no_auto_turn) {
        if (skill_has_body(bi.crouch_advance)) {
          change_action(state, obj_idx, assets, bi.crouch_advance);
        }
        obj.facing = 1;
        return 0;
      }
      change_action(state, obj_idx, assets, bi.crouch_retreat);
      return 0;
    }
    if (static_cast<uint32_t>(obj.action_id) == bi.mid_crouch ||
        static_cast<uint32_t>(obj.action_id) == bi.turn_crouching) {
      return 0;
    }
    if (no_auto_turn && (inp & guard_btn_mask) != 0U) {
      change_action(state, obj_idx, assets, bi.guard_crouch);
      return 0;
    }
    change_action(state, obj_idx, assets, bi.crouching);
    return 0;
  }

  if (posture == 2U) {
    if ((pflags & 2U) != 0U && no_auto_turn && (inp & guard_btn_mask) != 0U) {
      change_action(state, obj_idx, assets, bi.guard_air);
    }
    return 0;
  }

  if (posture != 0U) return 0;

  if (slot.round_end_pose > 0) {
    if (slot.round_end_pose == 1) {
      obj.action_id = -1;
      change_action(state, obj_idx, assets, bi.victory);
      obj.combat_flags = (obj.combat_flags & ~8U) | 4U;
      return 1;
    }
    if (slot.round_end_pose == 2) {
      obj.action_id = -1;
      change_action(state, obj_idx, assets, bi.loss);
      obj.combat_flags = (obj.combat_flags & ~8U) | 4U;
      return 1;
    }
    if (slot.round_end_pose == 3) {
      obj.action_id = -1;
      change_action(state, obj_idx, assets, bi.draw);
      obj.combat_flags = (obj.combat_flags & ~8U) | 4U;
      return 1;
    }
  }

  if (!no_auto_turn && auto_turn_facing(state, ext, obj_idx, assets) != 0 &&
      skill_has_body(bi.turn_standing)) {
    change_action(state, obj_idx, assets, bi.turn_standing);
  }
  if (obj.y.raw < obj.floor_y.raw) {
    change_action(state, obj_idx, assets, bi.falling);
    obj.combat_flags = (obj.combat_flags & ~1U) | 2U;
    return 0;
  }
  if ((inp & InputBit::Down) != 0U) {
    change_action(state, obj_idx, assets, bi.mid_crouch);
    obj.combat_flags = (obj.combat_flags & ~2U) | 1U;
    return 0;
  }
  if ((inp & InputBit::Up) != 0U) {
    uint16_t jskill = bi.jump_up;
    if ((inp & InputBit::Forward) != 0U) {
      jskill = bi.front_jump;
      if (no_auto_turn) obj.facing = 0;
    } else if ((inp & InputBit::Back) != 0U) {
      if (no_auto_turn) {
        jskill = bi.front_jump;
        obj.facing = 1;
      } else {
        jskill = bi.back_jump;
      }
    }
    change_action(state, obj_idx, assets, jskill);
    obj.combat_flags = (obj.combat_flags & ~1U) | 2U;
    return 0;
  }

  if (!no_auto_turn || (inp & guard_btn_mask) == 0U) {
    if ((inp & InputBit::Forward) != 0U) {
      if (no_auto_turn) {
        if (obj.facing != 0) obj.action_id = -1;
        obj.facing = 0;
      }
      change_action(state, obj_idx, assets, bi.forward);
    } else if ((inp & InputBit::Back) != 0U) {
      if (no_auto_turn) {
        if (obj.facing != 1) obj.action_id = -1;
        obj.facing = 1;
        change_action(state, obj_idx, assets, bi.forward);
      } else {
        change_action(state, obj_idx, assets, bi.backward);
      }
    } else {
      if (static_cast<uint32_t>(obj.action_id) == bi.stand_from_crouch ||
          static_cast<uint32_t>(obj.action_id) == bi.turn_standing) {
        return 0;
      }
      change_action(state, obj_idx, assets, bi.standing);
    }
  } else {
    change_action(state, obj_idx, assets, bi.guard_stand);
  }
  return 0;
}

void update_fighter_transitions(
    SimState& state,
    SimRuntimeExt& ext,
    int32_t obj_idx,
    const MatchAssets& assets) {
  if (obj_idx < 0 || obj_idx >= kMaxObjects) return;
  Object& obj = state.objects[static_cast<size_t>(obj_idx)];
  const int32_t s = obj.owner_slot_idx;
  if (s < 0 || s >= kMaxPlayerSlots) return;
  const PlayerData* pd = assets.players[static_cast<size_t>(s)];
  if (!pd) return;
  PlayerSlot& slot = state.players[static_cast<size_t>(s)];

  if (state.match_phase == MatchPhase::RoundOver && (obj.combat_flags & 0x0cU) == 0U &&
      obj.y.raw == obj.floor_y.raw && obj.vy.raw == 0 && slot.round_end_pose > 0) {
    uint16_t pose_sk = 0U;
    if (slot.round_end_pose == 1) {
      pose_sk = pd->builtin_skills.victory;
    } else if (slot.round_end_pose == 2) {
      pose_sk = pd->builtin_skills.loss;
    } else if (slot.round_end_pose == 3) {
      pose_sk = pd->builtin_skills.draw;
    }
    if (pose_sk != 0U) {
      obj.action_id = -1;
      change_action(state, obj_idx, assets, pose_sk);
      obj.combat_flags = (obj.combat_flags & ~8U) | 4U;
      return;
    }
  }

  update_cpu_ai(state, ext, obj_idx, assets);

  if (obj.y.raw >= obj.floor_y.raw && obj.vy.raw > 0) {
    obj.y.raw = obj.floor_y.raw;
    obj.vy.raw = 0;
    obj.vx.raw = 0;
    obj.ay.raw = 0;
    obj.ax.raw = 0;
    obj.combat_flags &= ~3U;
    obj.action_id = -1;
    if (obj.branch_targets[0] == 0U) {
      auto_turn_facing(state, ext, obj_idx, assets);
      obj.combat_flags &= ~0x1cU;
      slot.combo = 0;
    } else {
      const uint32_t tgt = obj.branch_targets[0];
      const uint16_t act = static_cast<uint16_t>(tgt & 0xffffU);
      obj.action_id = static_cast<int32_t>(act);
      obj.step = static_cast<int32_t>(skill_start_block(pd->bank, act)) +
                 static_cast<int32_t>(tgt >> 16U);
      obj.branch_targets[0] = 0U;
      obj.combat_flags = (obj.combat_flags & ~8U) | 4U;
      obj.step_timer = 0;
      clear_object_boxes(obj);
    }
  }

  const uint32_t cstate = obj.combat_flags & 0x0cU;
  if (cstate == 0U) {
    const uint16_t matched_act = match_combo_or_command_for_slot(state, ext, obj_idx, *pd, 0);
    if (matched_act != 0U) {
      change_action(state, obj_idx, assets, matched_act);
      if ((obj.combat_flags & 3U) < 2U) {
        obj.ax.raw = 0;
        obj.vx.raw = 0;
      }
      obj.combat_flags = (obj.combat_flags & ~8U) | 4U;
      return;
    }
    update_basic_movement_and_guard(state, ext, obj_idx, assets);
  } else if (cstate != 8U) {
    // Active skill cancel evaluation when [C] cancel window is open
    const uint8_t cmode = slot.cancel_window[1] & 7U;
    if ((cmode == 1U && slot.hit_confirm_state >= 2) || cmode == 2U) {
      const uint16_t cancel_act = match_combo_or_command_for_slot(state, ext, obj_idx, *pd, 0);
      if (cancel_act != 0U) {
        const uint8_t filt = (slot.cancel_window[1] & 0x38U) >> 3U;
        bool allowed = false;
        if (filt == 0U) {
          const uint16_t st = skill_start_block(pd->bank, cancel_act);
          if (st < pd->bank.blocks.size()) {
            const uint8_t stype = pd->bank.blocks[st].raw[2];
            allowed = (slot.cancel_window[2] <= stype && stype <= slot.cancel_window[5]);
          }
        } else if (filt == 1U) {
          const uint16_t specific = static_cast<uint16_t>(slot.cancel_window[3]) |
                                    (static_cast<uint16_t>(slot.cancel_window[4]) << 8U);
          allowed = (specific != 0U && cancel_act == specific);
        }
        if (allowed) {
          obj.combat_flags &= ~0x10U;
          change_action(state, obj_idx, assets, cancel_act);
          slot.hit_confirm_state = 0;
        }
      }
    }
  }
}

void return_to_idle(SimState& state, SimRuntimeExt& ext, int32_t obj_idx, const MatchAssets& assets) {
  if (obj_idx < 0 || obj_idx >= kMaxObjects) return;
  Object& obj = state.objects[static_cast<size_t>(obj_idx)];
  const int32_t s = obj.owner_slot_idx;
  if (s < 0 || s >= kMaxPlayerSlots) return;
  const PlayerData* pd = assets.players[static_cast<size_t>(s)];
  if (!pd) return;
  PlayerSlot& slot = state.players[static_cast<size_t>(s)];
  const uint32_t inp = state.input.at(s, 0);

  clear_object_reaction(obj);
  clear_object_branches(obj);
  ext.slots[static_cast<size_t>(s)].corner_attacker_obj_idx = -1;
  obj.action_id = -1;
  obj.step_timer = 0;

  if (slot.round_end_pose == 1) {
    obj.action_id = -1;
    change_action(state, obj_idx, assets, pd->builtin_skills.victory);
    obj.combat_flags = (obj.combat_flags & ~8U) | 4U;
    return;
  }
  if (slot.round_end_pose == 2) {
    obj.action_id = -1;
    change_action(state, obj_idx, assets, pd->builtin_skills.loss);
    obj.combat_flags = (obj.combat_flags & ~8U) | 4U;
    return;
  }
  if (slot.round_end_pose == 3) {
    obj.action_id = -1;
    change_action(state, obj_idx, assets, pd->builtin_skills.draw);
    obj.combat_flags = (obj.combat_flags & ~8U) | 4U;
    return;
  }

  obj.combat_flags &= ~0x0cU;
  if ((obj.team_and_flags & 2U) != 0U) return;

  obj.combat_flags &= ~0x0fU;
  slot.combo = 0;
  slot.cancel_window.fill(0U);

  if (obj.y.raw == obj.floor_y.raw && obj.vy.raw == 0) {
    obj.vx.raw = 0;
    obj.ax.raw = 0;
    auto_turn_facing(state, ext, obj_idx, assets);
    if ((inp & InputBit::Down) != 0U) {
      obj.combat_flags |= 1U;
      update_fighter_transitions(state, ext, obj_idx, assets);
      return;
    }
  } else {
    obj.combat_flags |= 2U;
    set_action(state, obj_idx, assets, pd->builtin_skills.falling);
  }
  update_fighter_transitions(state, ext, obj_idx, assets);
}

}  // namespace detail

int32_t CombatEngine::apply_hp_delta(PlayerSlot& slot, const PlayerData& player, int32_t delta) {
  const int32_t max_hp = (slot.max_hp > 0) ? slot.max_hp
                                           : static_cast<int32_t>(player.settings.life_gauge_max);
  int32_t applied = delta;
  const int32_t guts_threshold = (static_cast<int32_t>(player.settings.start_pos) * max_hp) / 100;
  if (slot.hp <= guts_threshold && applied < 0) {
    int32_t mag = static_cast<int32_t>(
        (static_cast<int64_t>(player.settings.correct) * (-applied)) / 100);
    if (mag == 0) mag = 1;
    applied = -mag;
  }

  const int32_t next_hp = slot.hp + applied;
  if (next_hp > 0) {
    slot.hp = std::min(next_hp, max_hp);
    slot.trail_wait = 20;
    slot.damage_trail = std::max(0, slot.damage_trail - applied);
  } else {
    slot.hp = 0;
    slot.damage_trail = 0;
    slot.trail_wait = 0;
  }
  return applied;
}

void CombatEngine::apply_sp_delta(PlayerSlot& slot, const PlayerData& player, int32_t delta) {
  const int32_t max_bars =
      (slot.sp_max_bars > 0) ? slot.sp_max_bars
                             : static_cast<int32_t>(player.settings.special_max_stock);
  const int32_t max_sub =
      (slot.sp_max_sub > 0) ? slot.sp_max_sub
                            : static_cast<int32_t>(player.settings.special_gauge_max);
  if (max_bars == 0 || max_sub <= 0) return;

  slot.sp_sub += delta;
  while (slot.sp_sub < 0) {
    if (slot.sp_bars == 0) {
      slot.sp_sub = 0;
      break;
    }
    slot.sp_bars -= 1;
    slot.sp_sub += max_sub;
  }
  while (slot.sp_sub >= max_sub) {
    if (slot.sp_bars < max_bars) {
      slot.sp_sub -= max_sub;
      slot.sp_bars += 1;
    } else {
      slot.sp_sub = 0;
      break;
    }
  }
  if (slot.sp_bars >= max_bars) {
    slot.sp_bars = max_bars;
    slot.sp_sub = 0;
  }
}

void CombatEngine::process_throw_boxes(SimState& state, const MatchAssets& assets) {
  (void)detail::ext_for(state);

  for (int32_t i = 0; i < kMaxObjects; ++i) {
    Object& a = state.objects[static_cast<size_t>(i)];
    if (a.type != ObjectType::ScriptActor) continue;
    const CommonBank* bank_a = detail::select_bank(a, assets);
    if (!bank_a) continue;

    for (size_t ba = 0; ba < kMaxBoxesPerObject; ++ba) {
      const int32_t fa_idx = a.fa_block_indices[ba];
      if (fa_idx < 0 || static_cast<size_t>(fa_idx) >= bank_a->blocks.size()) continue;
      const CodeBlock& fa_blk = bank_a->blocks[static_cast<size_t>(fa_idx)];
      const WorldBox box_a = make_world_box(a, fa_blk);

      for (int32_t j = i + 1; j < kMaxObjects; ++j) {
        Object& b = state.objects[static_cast<size_t>(j)];
        if (b.type != ObjectType::ScriptActor || ((a.team_and_flags ^ b.team_and_flags) & 1U) != 0U) {
          continue;
        }
        if (a.owner_slot_idx == b.owner_slot_idx || a.owner_slot_idx < 0 ||
            a.owner_slot_idx >= kMaxPlayerSlots || b.owner_slot_idx < 0 ||
            b.owner_slot_idx >= kMaxPlayerSlots) {
          continue;
        }
        if ((b.combat_flags & 8U) != 0U) continue;
        const PlayerSlot& slot_a = state.players[static_cast<size_t>(a.owner_slot_idx)];
        if ((slot_a.team_mask & (1U << static_cast<uint32_t>(b.owner_slot_idx & 0x1f))) == 0U) {
          continue;
        }
        const CommonBank* bank_b = detail::select_bank(b, assets);
        if (!bank_b) continue;

        for (size_t bb = 0; bb < kMaxBoxesPerObject; ++bb) {
          const int32_t fb_idx = b.fa_block_indices[bb];
          if (fb_idx < 0 || static_cast<size_t>(fb_idx) >= bank_b->blocks.size()) continue;
          const CodeBlock& fb_blk = bank_b->blocks[static_cast<size_t>(fb_idx)];
          const WorldBox box_b = make_world_box(b, fb_blk);
          if (!boxes_overlap(box_a, box_b)) continue;

          if (fa_blk.raw[12] == 0U && fb_blk.raw[12] == 0U) {
            detail::clear_object_boxes(a);
            detail::clear_object_boxes(b);
            continue;
          }

          if (a.branch_targets[2] != 0U) {
            a.pending_action = a.branch_targets[2];
            a.branch_targets[2] = 0U;
            detail::clear_object_boxes(a);
            detail::clear_object_boxes(b);
          }
          if (b.branch_targets[2] != 0U) {
            b.pending_action = b.branch_targets[2];
            b.branch_targets[2] = 0U;
            detail::clear_object_boxes(a);
            detail::clear_object_boxes(b);
          }

          if (assets.kgt && (assets.kgt->base_flags & 2U) != 0U) {
            if (fa_blk.raw[12] != 0U || fb_blk.raw[12] != 0U) {
              int32_t sx = 0, sy = 0;
              compute_spark_midpoint(box_a, box_b, sx, sy);
              spawn_spark(state, 0, 0, 0, assets.kgt->builtin_skills[12], assets.kgt->bank, sx, sy);
            }
            PlayerSlot& sa = state.players[static_cast<size_t>(a.owner_slot_idx)];
            PlayerSlot& sb = state.players[static_cast<size_t>(b.owner_slot_idx)];
            if (sa.hit_confirm_state != 0) sa.hit_confirm_state = 2;
            if (sb.hit_confirm_state != 0) sb.hit_confirm_state = 2;
            detail::clear_object_boxes(a);
            detail::clear_object_boxes(b);
            const int32_t tstop = static_cast<int32_t>(assets.kgt->stiff_offset);
            a.hitstop = tstop;
            b.hitstop = tstop;
          }

          if ((fa_blk.raw[12] == 0U || fb_blk.raw[12] == 0U) &&
              (((fa_blk.raw[11] & 0x80U) != 0U) || ((fb_blk.raw[11] & 0x80U) != 0U))) {
            a.fa_block_indices[ba] = -1;
            b.fa_block_indices[bb] = -1;
            if (a.actor_subtype == ActorSubtype::Fighter && a.branch_targets[1] != 0U) {
              a.pending_action = a.branch_targets[1];
              a.branch_targets[1] = 0U;
            }
            if (b.actor_subtype == ActorSubtype::Fighter && b.branch_targets[1] != 0U) {
              b.pending_action = b.branch_targets[1];
              b.branch_targets[1] = 0U;
            }
          }
        }
      }
    }
  }
}

void CombatEngine::process_attack_collision(SimState& state, const MatchAssets& assets) {
  detail::SimRuntimeExt& ext = detail::ext_for(state);

  for (int32_t i = 0; i < kMaxObjects; ++i) {
    Object& atk = state.objects[static_cast<size_t>(i)];
    if (atk.type != ObjectType::ScriptActor || (atk.team_and_flags & 2U) != 0U ||
        (atk.combat_flags & 0x10U) != 0U) {
      continue;
    }
    const CommonBank* atk_bank = detail::select_bank(atk, assets);
    const PlayerData* atk_pd = detail::select_player(atk, assets);
    if (!atk_bank || atk.owner_slot_idx < 0 || atk.owner_slot_idx >= kMaxPlayerSlots) continue;
    PlayerSlot& atk_slot = state.players[static_cast<size_t>(atk.owner_slot_idx)];

    for (size_t bfa = 0; bfa < kMaxBoxesPerObject; ++bfa) {
      const int32_t fa_idx = atk.fa_block_indices[bfa];
      if (fa_idx < 0 || static_cast<size_t>(fa_idx) >= atk_bank->blocks.size()) continue;
      const CodeBlock& fa_blk = atk_bank->blocks[static_cast<size_t>(fa_idx)];
      const WorldBox fa_box = make_world_box(atk, fa_blk);

      for (int32_t j = 0; j < kMaxObjects; ++j) {
        Object& def = state.objects[static_cast<size_t>(j)];
        if (def.type != ObjectType::ScriptActor ||
            ((atk.team_and_flags ^ def.team_and_flags) & 1U) != 0U ||
            atk.owner_slot_idx == def.owner_slot_idx ||
            (def.team_and_flags & 2U) != 0U) {
          continue;
        }
        if (def.owner_slot_idx < 0 || def.owner_slot_idx >= kMaxPlayerSlots) continue;
        if ((atk_slot.team_mask & (1U << static_cast<uint32_t>(def.owner_slot_idx & 0x1f))) == 0U) {
          continue;
        }

        if (def.actor_subtype == ActorSubtype::Fighter) {
          const uint8_t hit_mask = fa_blk.raw[10];
          const bool on_ground = (def.y.raw == def.floor_y.raw && def.vy.raw == 0);
          if ((hit_mask & (on_ground ? 0x10U : 0x20U)) != 0U) continue;
          if ((hit_mask & 0x08U) != 0U && (def.combat_flags & 0x0cU) == 0x0cU) continue;
          if ((hit_mask & 0x80U) != 0U && (def.combat_flags & 0x0cU) == 0x08U) continue;
        }

        const CommonBank* def_bank = detail::select_bank(def, assets);
        const PlayerData* def_pd = detail::select_player(def, assets);
        if (!def_bank) continue;
        PlayerSlot& def_slot = state.players[static_cast<size_t>(def.owner_slot_idx)];

        for (size_t bfd = 0; bfd < kMaxBoxesPerObject; ++bfd) {
          const int32_t fd_idx = def.fd_block_indices[bfd];
          if (fd_idx < 0 || static_cast<size_t>(fd_idx) >= def_bank->blocks.size()) continue;
          const CodeBlock& fd_blk = def_bank->blocks[static_cast<size_t>(fd_idx)];
          if ((fd_blk.raw[10] & 6U) == 0U) continue;

          const WorldBox fd_box = make_world_box(def, fd_blk);
          if (!boxes_overlap(fa_box, fd_box)) continue;

          if (atk.actor_subtype == ActorSubtype::Fighter) {
            ext.slots[static_cast<size_t>(atk.owner_slot_idx)].locked_opp_obj_idx = j;
            ext.slots[static_cast<size_t>(def.owner_slot_idx)].locked_opp_obj_idx = i;
          }
          uint32_t def_inp = state.input.at(def.owner_slot_idx, 0);
          if (ext.slots[static_cast<size_t>(def.owner_slot_idx)].freeze_input_active != 0) {
            def_inp = ext.slots[static_cast<size_t>(def.owner_slot_idx)].frozen_input_mask;
          }
          atk.combat_flags |= 0x10U;

          if (atk.actor_subtype == ActorSubtype::Fighter) {
            atk.priority = (atk.team_and_flags & 1U) ? 80 : 81;
          }
          if (def.actor_subtype == ActorSubtype::Fighter) {
            def.priority = (atk.team_and_flags & 1U) ? 78 : 79;
          }

          if (def.actor_subtype != ActorSubtype::Fighter) {
            if (def.actor_subtype == ActorSubtype::SubObject && atk.branch_targets[2] != 0U) {
              atk.pending_action = atk.branch_targets[2];
              atk.branch_targets[2] = 0U;
            }
            break;
          }

          if (atk_slot.hit_confirm_state != 0) {
            atk_slot.hit_confirm_state = 2;
          }

          uint32_t back_mask = 1U;
          if (def_slot.opp_side >= 0 && def_pd && (def_pd->settings.flags & 8U) != 0U) {
            back_mask = (atk.x.raw <= def.x.raw) ? 2U : 1U;
          }

          bool guarded = false;
          if ((def.combat_flags & 0x0cU) == 0U && def_pd) {
            if (ext.slots[static_cast<size_t>(def.owner_slot_idx)].ctrl_mode == 0 && !def_slot.is_cpu) {
              const uint8_t dflags = def_pd->settings.flags;
              if ((dflags & 8U) == 0U) {
                if ((def_inp & back_mask) != 0U || ((dflags & 1U) != 0U && (def_inp & ~8U) == 0U)) {
                  guarded = true;
                }
              } else {
                const uint32_t gb = 1U << static_cast<uint32_t>((def_pd->settings.guard_button + 4U) & 0x1fU);
                if ((def_inp & gb) != 0U && ((dflags & 1U) == 0U || def_inp != 0U)) {
                  guarded = true;
                }
              }
            } else {
              const auto& def_ext = ext.slots[static_cast<size_t>(def.owner_slot_idx)];
              const int32_t gr = (def_ext.cpu_guard_rate > 0)
                                     ? def_ext.cpu_guard_rate
                                     : (def_slot.is_cpu
                                            ? (def_slot.ai_level > 0 ? def_slot.ai_level : 60)
                                            : 0);
              if ((state.rng.next() % 100) < gr) {
                guarded = true;
              }
            }
          }
          if ((def.combat_flags & 0x0cU) == 0x0cU) guarded = true;
          if ((fa_blk.raw[10] & 0x40U) != 0U) guarded = false;
          if (def_pd && (def_pd->settings.flags & 2U) == 0U && def.y.raw < def.floor_y.raw) {
            guarded = false;
          }

          const uint32_t raw_dmg = static_cast<uint32_t>(fa_blk.raw[12]);
          if (atk.reaction_block_index >= 0 &&
              static_cast<size_t>(atk.reaction_block_index) < atk_bank->blocks.size()) {
            const CodeBlock& rxn_blk = atk_bank->blocks[static_cast<size_t>(atk.reaction_block_index)];
            uint16_t rxn_id = 0U;
            if (def.y.raw < def.floor_y.raw) {
              rxn_id = guarded ? rxn_blk.u16(11) : rxn_blk.u16(5);
            } else if ((def_inp & InputBit::Down) == 0U) {
              rxn_id = guarded ? rxn_blk.u16(7) : rxn_blk.u16(1);
              if (guarded && def_slot.is_cpu && assets.kgt && rxn_id < 200U &&
                  (assets.kgt->hit_junction_active[rxn_id] & 1U) != 0U) {
                rxn_id = rxn_blk.u16(9);
              }
            } else {
              rxn_id = guarded ? rxn_blk.u16(9) : rxn_blk.u16(3);
              if (guarded && def_slot.is_cpu && assets.kgt && rxn_id < 200U &&
                  (assets.kgt->hit_junction_active[rxn_id] & 1U) != 0U) {
                rxn_id = rxn_blk.u16(7);
              }
            }

            if (rxn_id != 0U && def_pd && rxn_id < def_pd->hit_junctions.size()) {
              def.pending_action = def_pd->hit_junctions[rxn_id].hit_junction;
              if (assets.kgt && rxn_id < 200U && (assets.kgt->hit_junction_active[rxn_id] & 1U) != 0U) {
                guarded = false;
              }
              if (raw_dmg != 0U && atk_pd && rxn_id < atk_pd->hit_junctions.size() &&
                  atk_pd->hit_junctions[rxn_id].spark_skill != 0U) {
                int32_t sx = 0, sy = 0;
                compute_spark_midpoint(fa_box, fd_box, sx, sy);
                spawn_spark(state, atk.owner_slot_idx, atk.team_and_flags, atk.facing,
                            atk_pd->hit_junctions[rxn_id].spark_skill, atk_pd->bank, sx, sy);
              }
            }
          }

          if (guarded) {
            def.facing = atk.facing ^ 1;
            if (raw_dmg != 0U) {
              const int32_t stop = assets.kgt ? static_cast<int32_t>(assets.kgt->stiff_guard) : 0;
              def.hitstop = stop;
              atk.hitstop = stop;
              def.combat_flags |= 0x0cU;
              if ((fa_blk.raw[10] & 4U) != 0U && atk_pd && def_pd) {
                uint32_t chip = (static_cast<uint32_t>(atk_pd->settings.h_ratio) * raw_dmg) / 100U;
                if (chip == 0U) chip = 1U;
                apply_hp_delta(def_slot, *def_pd, -static_cast<int32_t>(chip));
                if (def_slot.hp == 0) {
                  def.pending_action = def_pd->builtin_skills.loss;
                }
              }
            }
            if (atk.branch_targets[1] != 0U) {
              atk.pending_action = atk.branch_targets[1];
              atk.branch_targets[1] = 0U;
            }
          } else {
            if ((fd_blk.raw[10] & 4U) != 0U) {
              atk_slot.hit_flags |= 3U;
              def_slot.hit_cnt += 1;
            }
            def.facing = atk.facing ^ 1;
            if (raw_dmg != 0U) {
              const int32_t stop = assets.kgt ? static_cast<int32_t>(assets.kgt->stiff_hit) : 0;
              def.hitstop = stop;
              atk.hitstop = stop;
              if (atk_pd) {
                apply_sp_delta(atk_slot, *atk_pd, atk_pd->settings.player_attacks_sp);
              }
              if (def_pd) {
                apply_sp_delta(def_slot, *def_pd, def_pd->settings.enemy_attacks_sp);
              }
              def.combat_flags = (def.combat_flags & ~4U) | 8U;
              const uint32_t c_rate = atk_pd ? static_cast<uint32_t>(atk_pd->settings.combo) : 0U;
              int32_t scaled = static_cast<int32_t>(raw_dmg) -
                               static_cast<int32_t>(
                                   (static_cast<int64_t>(c_rate) * def_slot.combo *
                                    static_cast<int32_t>(raw_dmg)) /
                                   100);
              if (scaled < 1) scaled = 1;
              int32_t final_dmg = (static_cast<int32_t>(fd_blk.raw[11]) * scaled) / 100;
              if (final_dmg < 1) final_dmg = 1;
              if (def_pd) {
                apply_hp_delta(def_slot, *def_pd, -final_dmg);
                if (def_slot.hp == 0) {
                  def.pending_action = def_pd->builtin_skills.loss;
                }
              }
              def_slot.combo += 1;
            }
            if (def_slot.combo > 1) {
              const int32_t cidx = ScriptVM::alloc_object(state);
              Object& co = state.objects[static_cast<size_t>(cidx)];
              co.type = ObjectType::Combo;
              co.priority = 94;
              co.x.raw = fd_box.cx * 0x10000;
              co.y.raw = fd_box.cy * 0x10000;
              co.img_id = 0;  // Non-ScriptActor Combo controller has no sprite of its own
              co.owner_slot_idx = def.owner_slot_idx;
              co.generic_state = def_slot.combo;
              co.obj_flags |= 0x40000000U;
            }
            if (atk.actor_subtype == ActorSubtype::Fighter) {
              atk_slot.hit_flags |= 1U;
              def_slot.hit_cnt += 1;
            } else if (atk.branch_targets[2] != 0U) {
              atk.pending_action = atk.branch_targets[2];
              atk.branch_targets[2] = 0U;
            }
          }

          if (atk.actor_subtype == ActorSubtype::Fighter || (atk.obj_flags & 0x20000000U) != 0U) {
            const int32_t owner_main = atk_slot.main_obj_idx;
            ext.slots[static_cast<size_t>(def.owner_slot_idx)].corner_attacker_obj_idx =
                (owner_main >= 0 && owner_main < kMaxObjects) ? owner_main : i;
          }
          break;
        }
      }
    }
  }
}

void CombatEngine::process_physics_and_pushbox(SimState& state, const MatchAssets& assets) {
  detail::SimRuntimeExt& ext = detail::ext_for(state);

  for (int32_t i = 0; i < kMaxObjects; ++i) {
    Object& o = state.objects[static_cast<size_t>(i)];
    if (o.type != ObjectType::ScriptActor) continue;
    if (o.hitstop == 0) {
      o.vx.raw += o.ax.raw;
      o.x.raw += o.vx.raw;
      o.vy.raw += o.ay.raw;
      o.y.raw += o.vy.raw;
    }
    if ((o.obj_flags & 0x20000000U) != 0U && o.parent_obj_idx >= 0 &&
        o.parent_obj_idx < kMaxObjects) {
      const Object& par = state.objects[static_cast<size_t>(o.parent_obj_idx)];
      const int32_t dx = static_cast<int32_t>(o.parent_offset_x) * 0x10000;
      o.x.raw = ((par.facing & 1) == 0) ? (par.x.raw + dx) : (par.x.raw - dx);
      o.y.raw = static_cast<int32_t>(o.parent_offset_y) * 0x10000 + par.y.raw;
    }

    if (o.actor_subtype == ActorSubtype::Fighter && o.owner_slot_idx >= 0 &&
        o.owner_slot_idx < kMaxPlayerSlots) {
      const int32_t s = o.owner_slot_idx;
      detail::PlayerSlotExt& s_ext = ext.slots[static_cast<size_t>(s)];
      const bool is_ko = (state.players[static_cast<size_t>(s)].hp == 0);
      o.x.raw += s_ext.corner_push_accum;
      s_ext.corner_push_accum = 0;

      if ((s_ext.throw_lock_flags & 0x10U) != 0U && s_ext.locked_opp_obj_idx >= 0 &&
          s_ext.locked_opp_obj_idx < kMaxObjects) {
        Object& opp = state.objects[static_cast<size_t>(s_ext.locked_opp_obj_idx)];
        if (opp.actor_subtype == ActorSubtype::Fighter) {
          opp.x.raw = ((o.facing & 1) == 0) ? (o.x.raw + s_ext.throw_snap_dx)
                                            : (o.x.raw - s_ext.throw_snap_dx);
          opp.y.raw = o.y.raw + s_ext.throw_snap_dy;
        }
      }

      const int32_t min_x = std::max<int32_t>(kWorldMinX, (state.cam_x + 50) * 0x10000);
      const int32_t max_x = std::min<int32_t>(kWorldMaxX, (state.cam_x + 590) * 0x10000);
      if (o.x.raw < min_x) {
        if (!is_ko && (o.combat_flags & 8U) != 0U && s_ext.corner_attacker_obj_idx >= 0 &&
            s_ext.corner_attacker_obj_idx < kMaxObjects) {
          const Object& atk = state.objects[static_cast<size_t>(s_ext.corner_attacker_obj_idx)];
          if ((atk.combat_flags & 0x0cU) != 8U && atk.owner_slot_idx >= 0 &&
              atk.owner_slot_idx < kMaxPlayerSlots) {
            const int32_t push = min_x - o.x.raw;
            if (push > 0) ext.slots[static_cast<size_t>(atk.owner_slot_idx)].corner_push_accum += push;
          }
        }
        o.x.raw = min_x;
      }
      if (o.x.raw > max_x) {
        if (!is_ko && (o.combat_flags & 8U) != 0U && s_ext.corner_attacker_obj_idx >= 0 &&
            s_ext.corner_attacker_obj_idx < kMaxObjects) {
          const Object& atk = state.objects[static_cast<size_t>(s_ext.corner_attacker_obj_idx)];
          if ((atk.combat_flags & 0x0cU) != 8U && atk.owner_slot_idx >= 0 &&
              atk.owner_slot_idx < kMaxPlayerSlots) {
            const int32_t push = o.x.raw - max_x;
            if (push > 0) ext.slots[static_cast<size_t>(atk.owner_slot_idx)].corner_push_accum -= push;
          }
        }
        o.x.raw = max_x;
      }

      if (o.branch_targets[3] != 0U && (o.x.raw <= (state.cam_x + 50) * 0x10000 ||
                                        o.x.raw >= (state.cam_x + 590) * 0x10000)) {
        o.pending_action = o.branch_targets[3];
        o.branch_targets[3] = 0U;
      }
    }

    if (static_cast<int32_t>(o.actor_subtype) >= 2) continue;
    const CommonBank* bank_a = detail::select_bank(o, assets);
    if (!bank_a) continue;
    const bool a_ko = (o.actor_subtype == ActorSubtype::Fighter && o.owner_slot_idx >= 0 &&
                       o.owner_slot_idx < kMaxPlayerSlots &&
                       state.players[static_cast<size_t>(o.owner_slot_idx)].hp == 0);

    for (size_t ba = 0; ba < kMaxBoxesPerObject; ++ba) {
      const int32_t fda = o.fd_block_indices[ba];
      if (fda < 0 || static_cast<size_t>(fda) >= bank_a->blocks.size()) continue;
      const CodeBlock& blka = bank_a->blocks[static_cast<size_t>(fda)];
      if ((blka.raw[10] & 1U) == 0U) continue;
      const WorldBox box_a = make_world_box(o, blka);

      for (int32_t j = i + 1; j < kMaxObjects; ++j) {
        Object& p = state.objects[static_cast<size_t>(j)];
        if (p.type != ObjectType::ScriptActor || ((p.team_and_flags ^ o.team_and_flags) & 1U) != 0U) {
          continue;
        }
        const CommonBank* bank_b = detail::select_bank(p, assets);
        if (!bank_b) continue;
        const bool b_ko = (p.actor_subtype == ActorSubtype::Fighter && p.owner_slot_idx >= 0 &&
                           p.owner_slot_idx < kMaxPlayerSlots &&
                           state.players[static_cast<size_t>(p.owner_slot_idx)].hp == 0);

        for (size_t bb = 0; bb < kMaxBoxesPerObject; ++bb) {
          const int32_t fdb = p.fd_block_indices[bb];
          if (fdb < 0 || static_cast<size_t>(fdb) >= bank_b->blocks.size()) continue;
          const CodeBlock& blkb = bank_b->blocks[static_cast<size_t>(fdb)];
          if ((blkb.raw[10] & 1U) == 0U) continue;
          const WorldBox box_b = make_world_box(p, blkb);
          if (!boxes_overlap(box_a, box_b)) continue;

          int32_t delta_a = 0;
          int32_t delta_b = 0;
          if (box_b.cx < box_a.cx) {
            delta_b = (box_b.hw - box_a.cx) + box_b.cx + box_a.hw;
            delta_a = -delta_b;
          } else {
            delta_a = (box_b.hw - box_b.cx) + box_a.hw + box_a.cx;
            delta_b = -delta_a;
          }

          const bool a_air = (o.y.raw < o.floor_y.raw);
          const bool b_air = (p.y.raw < p.floor_y.raw);
          if (a_air && !b_air) {
            if (!b_ko) o.x.raw += delta_b * 0x4000;
          } else if (!a_air && b_air) {
            if (!a_ko) p.x.raw += delta_a * 0x4000;
          } else {
            if (!b_ko) o.x.raw += delta_b * 0x4000;
            if (!a_ko) p.x.raw += delta_a * 0x4000;
          }
        }
      }
    }
  }
}

void CombatEngine::check_landing_and_cancel(SimState& state, const MatchAssets& assets) {
  (void)assets;
  detail::SimRuntimeExt& ext = detail::ext_for(state);
  for (int32_t s = 0; s < kMaxPlayerSlots; ++s) {
    PlayerSlot& slot = state.players[static_cast<size_t>(s)];
    if (!slot.loaded || slot.main_obj_idx < 0 || slot.main_obj_idx >= kMaxObjects) continue;
    Object& main_obj = state.objects[static_cast<size_t>(slot.main_obj_idx)];
    if (main_obj.type != ObjectType::ScriptActor || main_obj.pending_action != 0U) continue;

    const int32_t opp_idx = ext.slots[static_cast<size_t>(s)].locked_opp_obj_idx;
    if (opp_idx >= 0 && opp_idx < kMaxObjects && slot.hit_flags != 0U) {
      const Object& opp = state.objects[static_cast<size_t>(opp_idx)];
      if (opp.owner_slot_idx >= 0 && opp.owner_slot_idx < kMaxPlayerSlots) {
        const PlayerSlot& opp_slot = state.players[static_cast<size_t>(opp.owner_slot_idx)];
        if (opp_slot.hit_flags == 0U && opp_slot.hit_cnt != 0) {
          if (main_obj.branch_targets[2] != 0U) {
            main_obj.pending_action = main_obj.branch_targets[2];
            main_obj.branch_targets[2] = 0U;
          }
          if ((slot.hit_flags & 2U) != 0U && main_obj.branch_targets[5] != 0U) {
            main_obj.pending_action = main_obj.branch_targets[5];
            main_obj.branch_targets[5] = 0U;
          }
        }
      }
    }
  }
}

void CombatEngine::update_camera(SimState& state) {
  detail::SimRuntimeExt& ext = detail::ext_for(state);
  auto slot_cached_x = [&](int32_t s, const Object& o) -> int32_t {
    const auto& sx = ext.slots[static_cast<size_t>(s)];
    return sx.has_cached_pos ? sx.cached_x : o.x.raw;
  };
  auto slot_cached_y = [&](int32_t s, const Object& o) -> int32_t {
    const auto& sx = ext.slots[static_cast<size_t>(s)];
    return sx.has_cached_pos ? sx.cached_y : o.y.raw;
  };

  if (state.mode == GameMode::VsSingle || state.mode == GameMode::ArcadeStory) {
    int64_t sum_x = 0;
    int64_t sum_y = 0;
    int32_t cnt = 0;
    for (int32_t s = 0; s < kMaxPlayerSlots; ++s) {
      const PlayerSlot& slot = state.players[static_cast<size_t>(s)];
      if (!slot.loaded) continue;
      if (slot.main_obj_idx >= 0 && slot.main_obj_idx < kMaxObjects) {
        const Object& o = state.objects[static_cast<size_t>(slot.main_obj_idx)];
        if (o.type == ObjectType::ScriptActor && o.actor_subtype == ActorSubtype::Fighter) {
          sum_x += slot_cached_x(s, o);
          sum_y += slot_cached_y(s, o);
          ++cnt;
        }
      }
    }
    if (cnt > 0) {
      const int32_t avg_x_px = trunc_div16(static_cast<int32_t>(sum_x / cnt));
      const int32_t avg_y_px = trunc_div16(static_cast<int32_t>(sum_y / cnt));
      state.cam_x = ((avg_x_px - 320) + state.cam_x) / 2;
      state.cam_y = ((avg_y_px - 320) + state.cam_y) / 2;
    }
  } else if (state.mode == GameMode::VsTeam) {
    const int32_t i0 = state.players[0].main_obj_idx;
    const int32_t i1 = state.players[1].main_obj_idx;
    if (i0 >= 0 && i0 < kMaxObjects && i1 >= 0 && i1 < kMaxObjects) {
      const int64_t sx = static_cast<int64_t>(slot_cached_x(0, state.objects[static_cast<size_t>(i0)])) +
                         static_cast<int64_t>(slot_cached_x(1, state.objects[static_cast<size_t>(i1)]));
      const int64_t sy = static_cast<int64_t>(slot_cached_y(0, state.objects[static_cast<size_t>(i0)])) +
                         static_cast<int64_t>(slot_cached_y(1, state.objects[static_cast<size_t>(i1)]));
      const int32_t mx = trunc_div16(static_cast<int32_t>(sx / 2));
      const int32_t my = trunc_div16(static_cast<int32_t>(sy / 2));
      state.cam_x = ((mx - 320) + state.cam_x) / 2;
      state.cam_y = ((my - 320) + state.cam_y) / 2;
    }
  }

  state.cam_x = std::clamp<int32_t>(state.cam_x, 0, 1280 - kCanvasWidth);
  state.cam_y = std::clamp<int32_t>(state.cam_y, 0, 960 - kCanvasHeight);
}

void CombatEngine::step_logic_tick(
    SimState& state,
    const MatchAssets& assets,
    SoundTriggerFn on_sound,
    void* sound_user) {
  detail::SimRuntimeExt& ext = detail::ext_for(state);
  if (state.paused) return;

  state.tick_count += 1;
  ext.seen_nonzero_tick = true;

  for (int32_t s = 0; s < kMaxPlayerSlots; ++s) {
    const PlayerSlot& slot = state.players[static_cast<size_t>(s)];
    auto& s_ext = ext.slots[static_cast<size_t>(s)];
    if (!s_ext.has_cached_pos && slot.loaded && slot.main_obj_idx >= 0 &&
        slot.main_obj_idx < kMaxObjects) {
      const Object& o = state.objects[static_cast<size_t>(slot.main_obj_idx)];
      s_ext.cached_x = o.x.raw;
      s_ext.cached_y = o.y.raw;
      s_ext.has_cached_pos = true;
    }
  }

  ext.global_flags ^= 1U;
  step_shake_channel(state.shake[0], ext.global_flags, state.rng);
  step_shake_channel(state.shake[1], ext.global_flags, state.rng);

  if (state.match_phase == MatchPhase::FightActive && state.round_timer_cs > 0) {
    state.round_timer_cs -= 1;
  }

  for (auto& s : state.players) {
    s.hit_flags = 0U;
    s.hit_cnt = 0;
  }

  // Advance PendingDelete objects to Free before building tick execution list
  for (auto& o : state.objects) {
    if (o.type == ObjectType::PendingDelete) {
      detail::reset_object_fields(o);
    }
  }

  // FUN_0040af30 (ObjType03 camera update) dispatches before Fighter StepScript (priority 80)
  update_camera(state);

  ScriptVM::rebuild_render_order(state);
  const std::vector<int32_t> order_snapshot = state.sorted_render_order;
  for (int32_t idx : order_snapshot) {
    ScriptVM::step_object(state, idx, assets, on_sound, sound_user);
  }

  process_throw_boxes(state, assets);
  process_attack_collision(state, assets);
  process_physics_and_pushbox(state, assets);
  check_landing_and_cancel(state, assets);
  ScriptVM::rebuild_render_order(state);
}

}  // namespace fm2k
