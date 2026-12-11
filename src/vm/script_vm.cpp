#include "vm_internal.hpp"

#include <algorithm>
#include <array>

namespace fm2k {
namespace {

uint32_t read_u24(const CodeBlock& blk, size_t offset) {
  return static_cast<uint32_t>(blk.raw[offset]) |
         (static_cast<uint32_t>(blk.raw[offset + 1]) << 8U) |
         (static_cast<uint32_t>(blk.raw[offset + 2]) << 16U);
}

int32_t fixed_floor_px(Fixed16_16 v) {
  return (v.raw + ((v.raw >> 31) & 0xffff)) >> 16;
}

void update_afterimage_recording(SimState& state, detail::SimRuntimeExt& ext, int32_t obj_idx) {
  const Object& obj = state.objects[static_cast<size_t>(obj_idx)];
  if (obj.afterimage_slot == 0 || obj.afterimage_slot > kMaxAfterimages) return;
  AfterimageTrail& trail = state.afterimages[obj.afterimage_slot];
  if (!trail.active || trail.time == 0) return;

  auto& rt = ext.afterimages[obj.afterimage_slot];
  rt.countdown -= 1;
  if (rt.countdown < 0) {
    rt.countdown = static_cast<int32_t>(trail.time);
    auto& entry = rt.entries[static_cast<size_t>(rt.write_idx)];
    entry.active = true;
    entry.x = obj.x.raw;
    entry.y = obj.y.raw;
    // Note: step points one past the active [I] block during display
    entry.block_index = obj.step > 0 ? (obj.step - 1) : 0;
    entry.flip_and_facing = static_cast<uint32_t>(obj.facing * 4);
    rt.write_idx = (rt.write_idx + 1) % kMaxAfterimages;
  }
}

void step_color_lerp(SimState& state, detail::SimRuntimeExt& ext, int32_t obj_idx) {
  auto& lerp = ext.color_lerps[static_cast<size_t>(obj_idx)];
  if (lerp.type == 0 || lerp.total_ticks <= 0 || lerp.current_ticks <= 0) return;

  Object& obj = state.objects[static_cast<size_t>(obj_idx)];
  const int32_t rem_pct = (lerp.current_ticks * 100) / lerp.total_ticks;
  const int32_t elapsed_pct = 100 - rem_pct;

  if (lerp.type == 3) {
    const int32_t rp = static_cast<int32_t>(state.rng.next() % 100);
    const int32_t ip = 100 - rp;
    for (size_t c = 0; c < 4; ++c) {
      obj.tint_rgba[c] = (lerp.start_rgba[c] * ip + lerp.target_rgba[c] * rp) / 100;
    }
  } else if (lerp.type == 2 && (ext.global_flags & 1U) != 0U) {
    obj.tint_rgba = lerp.target_rgba;
  } else {
    for (size_t c = 0; c < 4; ++c) {
      obj.tint_rgba[c] = (lerp.start_rgba[c] * elapsed_pct + lerp.target_rgba[c] * rem_pct) / 100;
    }
  }
  lerp.current_ticks -= 1;
}

int16_t* resolve_var_ptr(SimState& state, Object& obj, uint8_t descriptor) {
  const uint8_t scope = static_cast<uint8_t>(descriptor >> 6U);
  const size_t idx = static_cast<size_t>(descriptor & 0x3fU);
  if (idx >= kNumVars) return nullptr;
  switch (scope) {
    case 0:
      return &obj.local_vars[idx];
    case 1:
      if (obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
        return &state.players[static_cast<size_t>(obj.owner_slot_idx)].slot_vars[idx];
      }
      return nullptr;
    case 2:
      return &state.global_vars[idx];
    default:
      return nullptr;
  }
}

int32_t read_var_rhs(const SimState& state, const Object& obj, const CodeBlock& blk) {
  if ((blk.raw[5] & 0x80U) == 0U) {
    return static_cast<int32_t>(blk.i16(7));
  }
  const uint8_t desc = blk.raw[6];
  const uint8_t scope = static_cast<uint8_t>(desc >> 6U);
  const size_t idx = static_cast<size_t>(desc & 0x3fU);
  switch (scope) {
    case 0:
      return idx < kNumVars ? obj.local_vars[idx] : 0;
    case 1:
      if (obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots && idx < kNumVars) {
        return state.players[static_cast<size_t>(obj.owner_slot_idx)].slot_vars[idx];
      }
      return 0;
    case 2:
      return idx < kNumVars ? state.global_vars[idx] : 0;
    case 3:
      switch (idx) {
        case 0:
          return fixed_floor_px(obj.x);
        case 1:
          return fixed_floor_px(obj.y);
        case 2:
          return state.cam_x;
        case 3:
          return state.cam_y;
        case 4:
          if (obj.parent_obj_idx >= 0 && obj.parent_obj_idx < kMaxObjects) {
            return fixed_floor_px(state.objects[static_cast<size_t>(obj.parent_obj_idx)].x);
          }
          return 0;
        case 5:
          if (obj.parent_obj_idx >= 0 && obj.parent_obj_idx < kMaxObjects) {
            return fixed_floor_px(state.objects[static_cast<size_t>(obj.parent_obj_idx)].y);
          }
          return 0;
        case 6:
          return state.round_timer_cs / 100;
        case 7:
          return state.round_num;
        default:
          return 0;
      }
    default:
      return 0;
  }
}

void jump_to_skill(Object& obj, const CommonBank& bank, uint16_t action_id, uint8_t block_offset) {
  obj.has_rc_override = false;
  obj.action_id = static_cast<int32_t>(action_id);
  const uint16_t base = detail::skill_start_block(bank, action_id);
  obj.step = static_cast<int32_t>(base) + static_cast<int32_t>(block_offset);
}

void trigger_command_jump_zero(
    SimState& state,
    detail::SimRuntimeExt& ext,
    int32_t obj_idx,
    const PlayerData& player) {
  Object& obj = state.objects[static_cast<size_t>(obj_idx)];
  const int32_t slot_idx = obj.owner_slot_idx;
  if (slot_idx < 0 || slot_idx >= kMaxPlayerSlots) return;
  PlayerSlot& slot = state.players[static_cast<size_t>(slot_idx)];

  int32_t abs_dx_px = 0;
  const int32_t opp_obj_idx = ext.slots[static_cast<size_t>(slot_idx)].locked_opp_obj_idx;
  if (opp_obj_idx >= 0 && opp_obj_idx < kMaxObjects) {
    const int64_t diff = static_cast<int64_t>(obj.x.raw) -
                         static_cast<int64_t>(state.objects[static_cast<size_t>(opp_obj_idx)].x.raw);
    abs_dx_px = fixed_floor_px(Fixed16_16{static_cast<int32_t>(diff < 0 ? -diff : diff)});
  }

  const bool airborne = (obj.y.raw < obj.floor_y.raw);
  const bool crouching = ((obj.combat_flags & 3U) == 1U);
  const int32_t throw_range_px = detail::find_throw_range_px(obj, player);
  uint16_t matched_action = 0;
  int32_t matched_cmd = -1;
  if (CommandRecognizer::match_player_commands(
          player,
          state.input,
          slot_idx,
          slot.last_com,
          airborne,
          crouching,
          abs_dx_px,
          throw_range_px,
          matched_action,
          matched_cmd) &&
      matched_action != 0U) {
    obj.action_id = static_cast<int32_t>(matched_action);
    obj.step = static_cast<int32_t>(detail::skill_start_block(player.bank, matched_action));
    if (matched_cmd >= 0) {
      slot.last_com = matched_cmd + 1;
    }
  }
}

void handle_skill_end(
    SimState& state,
    detail::SimRuntimeExt& ext,
    int32_t obj_idx,
    const MatchAssets& assets,
    const CommonBank& bank,
    const PlayerData* player) {
  Object& obj = state.objects[static_cast<size_t>(obj_idx)];

  if (obj.call_return != 0U) {
    const uint16_t ret_action = static_cast<uint16_t>(obj.call_return & 0xffffU);
    const uint32_t ret_off = (obj.call_return >> 16U) + 1U;
    obj.action_id = static_cast<int32_t>(ret_action);
    obj.step = static_cast<int32_t>(detail::skill_start_block(bank, ret_action)) +
               static_cast<int32_t>(ret_off);
    obj.call_return = 0U;
    return;
  }

  if (obj.loop_count != 0U) {
    obj.loop_count -= 1U;
    if (obj.loop_count == 0U) {
      const uint16_t ret_action = static_cast<uint16_t>(obj.loop_return & 0xffffU);
      const uint32_t ret_off = (obj.loop_return >> 16U) + 1U;
      obj.action_id = static_cast<int32_t>(ret_action);
      obj.step = static_cast<int32_t>(detail::skill_start_block(bank, ret_action)) +
                 static_cast<int32_t>(ret_off);
    } else {
      const uint16_t loop_action = static_cast<uint16_t>(obj.loop_target & 0xffffU);
      const uint32_t loop_off = obj.loop_target >> 16U;
      obj.action_id = static_cast<int32_t>(loop_action);
      obj.step = static_cast<int32_t>(detail::skill_start_block(bank, loop_action)) +
                 static_cast<int32_t>(loop_off);
    }
    return;
  }

  obj.step_timer = 0;
  detail::clear_object_branches(obj);
  obj.combat_flags &= ~0x10U;

  switch (obj.actor_subtype) {
    case ActorSubtype::Fighter: {
      if (obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
        ext.slots[static_cast<size_t>(obj.owner_slot_idx)].throw_lock_flags = 0;
        state.players[static_cast<size_t>(obj.owner_slot_idx)].last_com = 0;
        state.players[static_cast<size_t>(obj.owner_slot_idx)].hit_confirm_state = 0;
      }
      obj.prev_action_id = -1;
      detail::return_to_idle(state, ext, obj_idx, assets);
      break;
    }
    case ActorSubtype::SubObject: {
      if (player) {
        const uint32_t cur = static_cast<uint32_t>(obj.action_id);
        if (cur == player->builtin_skills.char_select_pic) {
          if (obj.img_id == 0) {
            detail::destroy_object(state, ext, obj_idx);
            return;
          }
          obj.step = static_cast<int32_t>(detail::skill_start_block(bank, cur));
          return;
        }
        if (cur == player->builtin_skills.stage_face_pic && obj.img_id != 0) {
          obj.action_id = static_cast<int32_t>(cur);
          obj.step = static_cast<int32_t>(detail::skill_start_block(bank, cur));
          return;
        }
      }
      detail::destroy_object(state, ext, obj_idx);
      break;
    }
    case ActorSubtype::KgtHud: {
      if (static_cast<uint32_t>(obj.action_id) < bank.skills.size() &&
          (bank.skills[static_cast<size_t>(obj.action_id)].type & 0x20U) != 0U) {
        detail::destroy_object(state, ext, obj_idx);
        return;
      }
      if (obj.img_id == 0) {
        detail::destroy_object(state, ext, obj_idx);
        return;
      }
      obj.step = static_cast<int32_t>(detail::skill_start_block(bank, static_cast<uint32_t>(obj.action_id)));
      break;
    }
    case ActorSubtype::Demo:
    case ActorSubtype::Stage:
    case ActorSubtype::OverlayChild: {
      if (obj.img_id == 0) {
        detail::destroy_object(state, ext, obj_idx);
        return;
      }
      obj.step = static_cast<int32_t>(detail::skill_start_block(bank, static_cast<uint32_t>(obj.action_id)));
      break;
    }
  }
}

void execute_obj_spawn(
    SimState& state,
    detail::SimRuntimeExt& ext,
    int32_t obj_idx,
    const CodeBlock& blk,
    const CommonBank& bank) {
  Object& parent = state.objects[static_cast<size_t>(obj_idx)];
  const int32_t subtype_i = static_cast<int32_t>(parent.actor_subtype);
  const uint8_t spawn_flags = blk.raw[1];
  const uint8_t sub_slot = blk.raw[12];

  if (subtype_i < 2 && (spawn_flags & 4U) == 0U && sub_slot < kMaxSubObjects &&
      parent.owner_slot_idx >= 0 && parent.owner_slot_idx < kMaxPlayerSlots) {
    int32_t& existing_idx =
        state.players[static_cast<size_t>(parent.owner_slot_idx)].subobj_indices[sub_slot];
    if (existing_idx >= 0 && existing_idx < kMaxObjects &&
        state.objects[static_cast<size_t>(existing_idx)].type != ObjectType::Free) {
      const uint16_t jump_skill = blk.u16(5);
      if (jump_skill != 0U) {
        jump_to_skill(parent, bank, jump_skill, blk.raw[7]);
        return;
      }
      detail::destroy_object(state, ext, existing_idx);
      existing_idx = -1;
    }
  }

  const uint16_t target_skill = blk.u16(2);
  if (target_skill == 0U) {
    parent.step += 1;
    return;
  }

  bool is_parent_relative = true;
  if (parent.actor_subtype == ActorSubtype::KgtHud) {
    const uint32_t stype = (target_skill < bank.skills.size()) ? bank.skills[target_skill].type : 0U;
    is_parent_relative = (stype & 9U) != 0U;
  } else if (parent.actor_subtype == ActorSubtype::Demo) {
    is_parent_relative = false;
  } else if (parent.actor_subtype == ActorSubtype::Stage) {
    is_parent_relative = true;
  } else {
    is_parent_relative = ((spawn_flags & 0x40U) == 0U);
  }

  int32_t spawn_x = static_cast<int32_t>(blk.i16(8)) * 0x10000;
  int32_t spawn_y = static_cast<int32_t>(blk.i16(10)) * 0x10000;
  if (is_parent_relative) {
    const int32_t dx = (parent.facing == 0) ? spawn_x : -spawn_x;
    spawn_x = parent.x.raw + dx;
    spawn_y = parent.y.raw + spawn_y;
  }

  int32_t child_prio = parent.priority;
  const uint8_t prio_mode = static_cast<uint8_t>(spawn_flags & 3U);
  if (prio_mode == 0U) {
    child_prio = std::max<int32_t>(10, parent.priority - 1);
  } else if (prio_mode == 1U) {
    child_prio = std::min<int32_t>(127, parent.priority + 1);
  } else if (prio_mode == 2U) {
    child_prio = static_cast<int32_t>(blk.raw[13]);
  }

  const int32_t child_idx = ScriptVM::alloc_object(state);
  Object& parent_ref = state.objects[static_cast<size_t>(obj_idx)];
  Object& child = state.objects[static_cast<size_t>(child_idx)];
  child.type = ObjectType::ScriptActor;
  child.priority = std::clamp<int32_t>(child_prio, 0, 127);
  child.x.raw = spawn_x;
  child.y.raw = spawn_y;
  child.floor_y.raw = parent_ref.floor_y.raw;
  child.owner_slot_idx = parent_ref.owner_slot_idx;
  child.team_and_flags = parent_ref.team_and_flags;
  child.facing = parent_ref.facing;
  child.parent_obj_idx = obj_idx;
  child.action_id = static_cast<int32_t>(target_skill);
  child.step = static_cast<int32_t>(detail::skill_start_block(bank, target_skill)) +
               static_cast<int32_t>(blk.raw[4]);

  switch (parent_ref.actor_subtype) {
    case ActorSubtype::Fighter:
    case ActorSubtype::SubObject:
    case ActorSubtype::OverlayChild:
      child.actor_subtype = ActorSubtype::SubObject;
      break;
    case ActorSubtype::KgtHud:
      child.actor_subtype = ActorSubtype::KgtHud;
      if (parent_ref.generic_state == 10 || parent_ref.generic_state == 11 ||
          parent_ref.generic_state == 20 || parent_ref.generic_state == 21) {
        child.generic_state = parent_ref.generic_state;
      }
      break;
    case ActorSubtype::Demo:
      child.actor_subtype = ActorSubtype::Demo;
      break;
    case ActorSubtype::Stage:
      child.actor_subtype = ActorSubtype::Stage;
      break;
  }

  if (is_parent_relative) {
    child.obj_flags |= 0x40000000U;
  }
  if (subtype_i < 2) {
    if ((spawn_flags & 4U) == 0U && sub_slot < kMaxSubObjects &&
        parent_ref.owner_slot_idx >= 0 && parent_ref.owner_slot_idx < kMaxPlayerSlots) {
      state.players[static_cast<size_t>(parent_ref.owner_slot_idx)].subobj_indices[sub_slot] = child_idx;
    }
    if ((spawn_flags & 8U) != 0U) {
      child.obj_flags |= 0x80000000U;
    }
  }
  if ((spawn_flags & 0x20U) != 0U) {
    child.obj_flags |= 0x20000000U;
    child.parent_offset_x = blk.i16(8);
    child.parent_offset_y = blk.i16(10);
  }
  parent_ref.step += 1;
}

}  // namespace

int32_t ScriptVM::alloc_object(SimState& state) {
  for (int32_t i = 0; i < kMaxObjects - 1; ++i) {
    Object& obj = state.objects[static_cast<size_t>(i)];
    if (obj.type == ObjectType::Free) {
      detail::reset_object_fields(obj);
      return i;
    }
  }
  const int32_t fallback = kMaxObjects - 1;
  detail::reset_object_fields(state.objects[static_cast<size_t>(fallback)]);
  return fallback;
}

void ScriptVM::rebuild_render_order(SimState& state) {
  std::array<std::vector<int32_t>, kNumBuckets> buckets;
  size_t total = 0;
  for (int32_t i = 0; i < kMaxObjects; ++i) {
    const Object& obj = state.objects[static_cast<size_t>(i)];
    if (obj.type == ObjectType::Free || obj.type == ObjectType::PendingDelete) {
      continue;
    }
    const int32_t prio = std::clamp<int32_t>(obj.priority, 0, kNumBuckets - 1);
    buckets[static_cast<size_t>(prio)].push_back(i);
    ++total;
  }
  state.sorted_render_order.clear();
  state.sorted_render_order.reserve(total);
  for (const auto& bucket : buckets) {
    for (int32_t idx : bucket) {
      state.sorted_render_order.push_back(idx);
    }
  }
}

bool ScriptVM::step_object(
    SimState& state,
    int32_t obj_idx,
    const MatchAssets& assets,
    SoundTriggerFn on_sound,
    void* sound_user) {
  if (obj_idx < 0 || obj_idx >= kMaxObjects) return false;
  detail::SimRuntimeExt& ext = detail::ext_for(state);
  Object& obj = state.objects[static_cast<size_t>(obj_idx)];

  if (obj.type == ObjectType::Free) return false;
  if (obj.type == ObjectType::PendingDelete) {
    detail::reset_object_fields(obj);
    return false;
  }
  if (obj.type == ObjectType::Combo) {
    // FUN_0040ab10: Combo controller expires after 200 ticks or when combo count advances
    if (obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots &&
        obj.generic_state < state.players[static_cast<size_t>(obj.owner_slot_idx)].combo) {
      obj.step_timer = 1000;
    }
    obj.step_timer += 1;
    if (obj.step_timer > 200) {
      detail::destroy_object(state, ext, obj_idx);
    }
    return true;
  }
  if (obj.type != ObjectType::ScriptActor) {
    return true;
  }

  const CommonBank* bank = detail::select_bank(obj, assets);
  if (!bank || bank->blocks.empty()) {
    return false;
  }
  const PlayerData* player = detail::select_player(obj, assets);

  if (obj.afterimage_slot != 0) {
    update_afterimage_recording(state, ext, obj_idx);
  }
  step_color_lerp(state, ext, obj_idx);

  if (obj.pending_action != 0U) {
    obj.prev_action_id = -1;
    detail::set_action(state, obj_idx, assets, obj.pending_action & 0xffffU);
    obj.step += static_cast<int32_t>(obj.pending_action >> 16U);
    obj.step_timer = 0;
    obj.pending_action = 0U;
    obj.loop_count = 0U;
    detail::clear_object_branches(obj);
    detail::clear_object_reaction(obj);
    detail::clear_object_boxes(obj);
  } else {
    if (obj.hitstop != 0) {
      if (obj.hitstop > 0) {
        obj.hitstop -= 1;
      }
      return true;
    }

    if (obj.actor_subtype == ActorSubtype::Fighter) {
      if (obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
        ext.slots[static_cast<size_t>(obj.owner_slot_idx)].freeze_input_active = 0;
      }
      detail::update_nearest_opponent(state, ext, obj_idx, assets);
      detail::update_fighter_transitions(state, ext, obj_idx, assets);
      if (obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
        auto& slot = state.players[static_cast<size_t>(obj.owner_slot_idx)];
        auto& s_ext = ext.slots[static_cast<size_t>(obj.owner_slot_idx)];
        if (slot.trail_wait > 0) {
          slot.trail_wait -= 1;
        } else if (slot.damage_trail > 0) {
          slot.damage_trail -= 1;
        }
        s_ext.cached_x = obj.x.raw;
        s_ext.cached_y = obj.y.raw;
        s_ext.has_cached_pos = true;
      }
    } else if (obj.actor_subtype == ActorSubtype::SubObject) {
      if (obj.y.raw >= obj.floor_y.raw && obj.vy.raw > 0) {
        obj.y.raw = obj.floor_y.raw;
        obj.vx.raw = 0;
        obj.vy.raw = 0;
        obj.ax.raw = 0;
        obj.ay.raw = 0;
        obj.combat_flags &= ~3U;
        obj.prev_action_id = -1;
        if (obj.branch_targets[0] == 0U) {
          detail::auto_turn_facing(state, ext, obj_idx, assets);
          obj.combat_flags &= ~0x1cU;
        } else {
          const uint32_t tgt = obj.branch_targets[0];
          const uint16_t act = static_cast<uint16_t>(tgt & 0xffffU);
          obj.prev_action_id = static_cast<int32_t>(act);
          obj.step = static_cast<int32_t>(detail::skill_start_block(*bank, act)) +
                     static_cast<int32_t>(tgt >> 16U);
          obj.branch_targets[0] = 0U;
          obj.step_timer = 0;
          detail::clear_object_boxes(obj);
        }
      }
      const bool offscreen =
          (obj.x.raw < -0x320000 || obj.x.raw > 0x5320000 ||
           obj.y.raw < -0x320000 || obj.y.raw > 0x3f20000);
      if (offscreen && (obj.obj_flags & 0x20000000U) == 0U) {
        detail::destroy_object(state, ext, obj_idx);
        return false;
      }
      if ((obj.obj_flags & 0x20000000U) != 0U && obj.parent_obj_idx >= 0 &&
          obj.parent_obj_idx < kMaxObjects &&
          state.objects[static_cast<size_t>(obj.parent_obj_idx)].type == ObjectType::PendingDelete) {
        detail::destroy_object(state, ext, obj_idx);
        return false;
      }
    } else if (obj.actor_subtype == ActorSubtype::OverlayChild) {
      if (obj.parent_obj_idx < 0 || obj.parent_obj_idx >= kMaxObjects) {
        detail::destroy_object(state, ext, obj_idx);
        return false;
      }
      const Object& parent = state.objects[static_cast<size_t>(obj.parent_obj_idx)];
      if (parent.type == ObjectType::PendingDelete || parent.type == ObjectType::Free) {
        detail::destroy_object(state, ext, obj_idx);
        return false;
      }
      if (parent.img_id != -1) {
        return true;
      }
      obj.x.raw = parent.x.raw;
      obj.y.raw = parent.floor_y.raw;
      obj.facing = parent.facing;
    }
  }

  if (obj.step_timer >= 0) {
    obj.step_timer -= 100;
    if (obj.step_timer >= 0) {
      return true;
    }
  }

  // Multi-hit refresh: clear hit-connected bit when an active [FA] box with bit 1 runs
  for (int32_t b = 0; b < kMaxBoxesPerObject; ++b) {
    const int32_t fa_idx = obj.fa_block_indices[static_cast<size_t>(b)];
    if (fa_idx >= 0 && static_cast<size_t>(fa_idx) < bank->blocks.size()) {
      if ((bank->blocks[static_cast<size_t>(fa_idx)].raw[10] & 2U) != 0U) {
        obj.combat_flags &= ~0x10U;
      }
    }
  }

  for (int32_t steps_run = 0; steps_run < kMaxScriptStepsPerTick; ++steps_run) {
    const int32_t cur_end = detail::skill_end_block(*bank, static_cast<uint32_t>(obj.action_id));
    if (obj.step < 0 || obj.step >= cur_end || static_cast<size_t>(obj.step) >= bank->blocks.size()) {
      handle_skill_end(state, ext, obj_idx, assets, *bank, player);
      if (obj.type != ObjectType::ScriptActor) return false;
      continue;
    }

    const CodeBlock& blk = bank->blocks[static_cast<size_t>(obj.step)];
    const Opcode op = blk.opcode();

    switch (op) {
      case Opcode::M: {
        const int32_t dir = (obj.facing != 0) ? -1 : 1;
        const uint8_t flags = blk.raw[9];
        const bool is_set = (flags & 1U) == 0U;
        const int32_t vx_delta = static_cast<int32_t>(blk.i16(3)) * state.speed.vel_scale * dir;
        const int32_t vy_delta = static_cast<int32_t>(blk.i16(5)) * state.speed.vel_scale;
        const int32_t ax_delta = static_cast<int32_t>(blk.i16(1)) * state.speed.accel_scale * dir;
        const int32_t ay_delta = static_cast<int32_t>(blk.i16(7)) * state.speed.accel_scale;
        if ((flags & 2U) == 0U) obj.vx.raw = is_set ? vx_delta : (obj.vx.raw + vx_delta);
        if ((flags & 4U) == 0U) obj.vy.raw = is_set ? vy_delta : (obj.vy.raw + vy_delta);
        if ((flags & 8U) == 0U) obj.ax.raw = is_set ? ax_delta : (obj.ax.raw + ax_delta);
        if ((flags & 16U) == 0U) obj.ay.raw = is_set ? ay_delta : (obj.ay.raw + ay_delta);
        obj.step += 1;
        break;
      }

      case Opcode::DS: {
        const uint32_t val = read_u24(blk, 2);
        switch (blk.raw[1]) {
          case 1: obj.branch_targets[0] = val; break;  // on_land
          case 2: obj.branch_targets[2] = val; break;  // on_hit (0x6c)
          case 3: obj.branch_targets[1] = val; break;  // on_guard_branch (0x68)
          case 4: obj.branch_targets[3] = val; break;  // on_wall
          case 5: obj.branch_targets[4] = val; break;  // on_throw
          case 6: obj.branch_targets[5] = val; break;  // on_guard (0x78)
          default: break;
        }
        obj.step += 1;
        break;
      }

      case Opcode::S: {
        if (on_sound) {
          on_sound(sound_user, obj.actor_subtype, obj.owner_slot_idx, blk.u16(2));
        }
        obj.step += 1;
        break;
      }

      case Opcode::O: {
        execute_obj_spawn(state, ext, obj_idx, blk, *bank);
        break;
      }

      case Opcode::E:
      case Opcode::E_Alias: {
        if (obj.actor_subtype != ActorSubtype::Fighter) {
          detail::destroy_object(state, ext, obj_idx);
          return false;
        }
        handle_skill_end(state, ext, obj_idx, assets, *bank, player);
        break;
      }

      case Opcode::RC: {
        if (obj.actor_subtype == ActorSubtype::Fighter && blk.u16(2) != 0U &&
            obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
          const int32_t opp_idx = ext.slots[static_cast<size_t>(obj.owner_slot_idx)].locked_opp_obj_idx;
          if (opp_idx >= 0 && opp_idx < kMaxObjects) {
            Object& opp = state.objects[static_cast<size_t>(opp_idx)];
            const uint8_t rc_flags = blk.raw[1];
            const int32_t self_team = static_cast<int32_t>(obj.team_and_flags & 1U);
            const int32_t opp_team = static_cast<int32_t>(opp.team_and_flags & 1U);
            if ((rc_flags & 1U) == 0U) {
              obj.priority = (self_team != 0 ? 79 : 80) - 1;
              opp.priority = (opp_team != 0 ? 79 : 80) + 1;
            } else {
              obj.priority = (self_team != 0 ? 79 : 80) + 1;
              opp.priority = (opp_team != 0 ? 79 : 80) - 1;
            }
            const int32_t dx = static_cast<int32_t>(blk.i16(4)) * 0x10000;
            const int32_t dy = static_cast<int32_t>(blk.i16(6)) * 0x10000;
            opp.x.raw = (obj.facing == 0) ? (obj.x.raw + dx) : (obj.x.raw - dx);
            opp.facing = ((obj.facing == 0) ? ((rc_flags & 4U) ? 0 : 1) : ((rc_flags & 4U) ? 1 : 0));
            opp.y.raw = obj.y.raw + dy;
            detail::clear_object_boxes(obj);
            opp.vx.raw = 0;
            opp.vy.raw = 0;
            opp.ax.raw = 0;
            opp.ay.raw = 0;
            if (opp.actor_subtype == ActorSubtype::Fighter) {
              const PlayerData* opp_pd = detail::select_player(opp, assets);
              const uint16_t ci_idx = blk.u16(2);
              if (opp_pd && ci_idx < opp_pd->common_images.size()) {
                const CommonImageRef& ci = opp_pd->common_images[ci_idx];
                opp.img_id = -1;
                opp.has_rc_override = true;
                opp.rc_override_block = CodeBlock{};
                opp.rc_override_block.raw[0] = static_cast<uint8_t>(Opcode::I);
                const uint16_t packed = static_cast<uint16_t>(
                    (ci.index & 0x1FFFU) | static_cast<uint16_t>((rc_flags & 0x0CU) << 12U));
                opp.rc_override_block.raw[3] = static_cast<uint8_t>(packed & 0xFFU);
                opp.rc_override_block.raw[4] = static_cast<uint8_t>(packed >> 8U);
                const uint16_t cx = static_cast<uint16_t>(ci.x);
                const uint16_t cy = static_cast<uint16_t>(ci.y);
                opp.rc_override_block.raw[5] = static_cast<uint8_t>(cx & 0xFFU);
                opp.rc_override_block.raw[6] = static_cast<uint8_t>(cx >> 8U);
                opp.rc_override_block.raw[7] = static_cast<uint8_t>(cy & 0xFFU);
                opp.rc_override_block.raw[8] = static_cast<uint8_t>(cy >> 8U);
              }
              opp.hitstop = 0;
              detail::clear_object_boxes(opp);
              detail::clear_object_reaction(opp);
              auto& slot_ext = ext.slots[static_cast<size_t>(obj.owner_slot_idx)];
              slot_ext.throw_lock_flags = static_cast<int32_t>(rc_flags | 0x20U);
              slot_ext.throw_snap_dx = dx;
              slot_ext.throw_snap_dy = dy;
              opp.combat_flags = (opp.combat_flags & ~5U) | 10U;
            }
            opp.hitstop = -1;
            obj.step += 1;
            break;
          }
        }
        obj.step += 1;
        break;
      }

      case Opcode::SF: {
        if (blk.raw[1] != 0U && blk.u16(2) != 0U) {
          const uint16_t base = detail::skill_start_block(*bank, static_cast<uint32_t>(obj.action_id));
          obj.loop_return = (static_cast<uint32_t>(obj.step - static_cast<int32_t>(base)) << 16U) |
                            static_cast<uint32_t>(obj.action_id);
          obj.loop_count = blk.raw[1];
          obj.loop_target = (static_cast<uint32_t>(blk.raw[4]) << 16U) | static_cast<uint32_t>(blk.u16(2));
          jump_to_skill(obj, *bank, blk.u16(2), blk.raw[4]);
          break;
        }
        obj.step += 1;
        break;
      }

      case Opcode::SG: {
        const uint16_t tgt = blk.u16(1);
        if (tgt != 0U) {
          jump_to_skill(obj, *bank, tgt, blk.raw[3]);
          break;
        }
        obj.step += 1;
        break;
      }

      case Opcode::SC: {
        const uint16_t tgt = blk.u16(1);
        if (tgt != 0U) {
          const uint16_t base = detail::skill_start_block(*bank, static_cast<uint32_t>(obj.action_id));
          obj.call_return = (static_cast<uint32_t>(obj.step - static_cast<int32_t>(base)) << 16U) |
                            static_cast<uint32_t>(obj.action_id);
          jump_to_skill(obj, *bank, tgt, blk.raw[3]);
          break;
        }
        obj.step += 1;
        break;
      }

      case Opcode::I: {
        const uint16_t dur = blk.u16(1);
        obj.img_id = -1;
        if (dur == 0U) {
          obj.step_timer = -1;
        } else {
          obj.step_timer += static_cast<int32_t>(dur) * state.speed.speed_pct;
        }
        obj.step += 1;
        return true;
      }

      case Opcode::EB: {
        const uint8_t eb_targets = blk.raw[8];
        if (blk.raw[1] != 0U) {
          auto set_lerp = [&](int32_t target_idx, const std::array<int32_t, 4>& start_vals) {
            if (target_idx < 0 || target_idx >= kMaxObjects) return;
            auto& cl = ext.color_lerps[static_cast<size_t>(target_idx)];
            cl.type = static_cast<int32_t>(blk.raw[1]);
            cl.start_rgba = start_vals;
            cl.target_rgba = {static_cast<int32_t>(blk.i8(2)), static_cast<int32_t>(blk.i8(3)),
                              static_cast<int32_t>(blk.i8(4)), static_cast<int32_t>(blk.i8(5))};
            cl.current_ticks = static_cast<int32_t>(blk.u16(6));
            cl.total_ticks = cl.current_ticks;
          };
          if ((eb_targets & 1U) != 0U) {
            set_lerp(obj_idx, obj.tint_rgba);
          }
          if ((eb_targets & 2U) != 0U && obj.owner_slot_idx >= 0 &&
              obj.owner_slot_idx < kMaxPlayerSlots) {
            set_lerp(ext.slots[static_cast<size_t>(obj.owner_slot_idx)].locked_opp_obj_idx,
                     {0, 0, 0, 0});
          }
        }
        if (blk.raw[9] != 0U) {
          state.shake[0].type = static_cast<int32_t>(blk.raw[9]);
          state.shake[0].current_offset = 0;
          state.shake[0].amplitude = static_cast<int32_t>(blk.raw[10]);
          state.shake[0].duration = static_cast<int32_t>(blk.raw[11]);
          state.shake[0].total_duration = state.shake[0].duration;
        }
        if (blk.raw[12] != 0U) {
          state.shake[1].type = static_cast<int32_t>(blk.raw[12]);
          state.shake[1].current_offset = 0;
          state.shake[1].amplitude = static_cast<int32_t>(blk.raw[13]);
          state.shake[1].duration = static_cast<int32_t>(blk.raw[14]);
          state.shake[1].total_duration = state.shake[1].duration;
        }
        obj.step += 1;
        break;
      }

      case Opcode::GS: {
        if (obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
          PlayerSlot& slot = state.players[static_cast<size_t>(obj.owner_slot_idx)];
          const int32_t req_bars = static_cast<int32_t>(blk.raw[6]);
          const uint16_t tgt = blk.u16(2);
          if ((blk.raw[5] & 1U) == 0U) {
            if (slot.sp_bars >= req_bars && tgt != 0U) {
              jump_to_skill(obj, *bank, tgt, blk.raw[4]);
              break;
            }
          } else {
            if (req_bars < slot.sp_bars) {
              slot.sp_bars += static_cast<int32_t>(blk.i8(7));
              if (slot.sp_bars < 0) {
                slot.sp_bars = 0;
              }
              const int32_t max_bars =
                  player ? static_cast<int32_t>(player->settings.special_max_stock) : slot.sp_max_bars;
              if (slot.sp_bars >= max_bars) {
                slot.sp_bars = max_bars;
                slot.sp_sub = 0;
              }
              obj.step += 1;
              break;
            }
            if (tgt == 0U && player) {
              trigger_command_jump_zero(state, ext, obj_idx, *player);
              jump_to_skill(obj, *bank, static_cast<uint16_t>(obj.action_id), blk.raw[4]);
              break;
            }
            if (tgt != 0U) {
              jump_to_skill(obj, *bank, tgt, blk.raw[4]);
              break;
            }
          }
        }
        obj.step += 1;
        break;
      }

      case Opcode::GL: {
        if (obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
          const PlayerSlot& slot = state.players[static_cast<size_t>(obj.owner_slot_idx)];
          const int32_t cmp_hp = static_cast<int32_t>(blk.u16(6));
          const uint16_t tgt = blk.u16(2);
          const bool cond = ((blk.raw[5] & 1U) == 0U) ? (slot.hp >= cmp_hp && tgt != 0U)
                                                      : (slot.hp <= cmp_hp);
          if (cond) {
            if (tgt == 0U && player) {
              trigger_command_jump_zero(state, ext, obj_idx, *player);
              obj.step += 1;
              break;
            }
            if (tgt != 0U) {
              jump_to_skill(obj, *bank, tgt, blk.raw[4]);
              break;
            }
          }
        }
        obj.step += 1;
        break;
      }

      case Opcode::RP: {
        if (obj.actor_subtype == ActorSubtype::Fighter && obj.owner_slot_idx >= 0 &&
            obj.owner_slot_idx < kMaxPlayerSlots) {
          const int32_t opp_idx = ext.slots[static_cast<size_t>(obj.owner_slot_idx)].locked_opp_obj_idx;
          if (opp_idx >= 0 && opp_idx < kMaxObjects) {
            Object& opp = state.objects[static_cast<size_t>(opp_idx)];
            const uint8_t rp_flags = blk.raw[1];
            const int32_t self_team = static_cast<int32_t>(obj.team_and_flags & 1U);
            const int32_t opp_team = static_cast<int32_t>(opp.team_and_flags & 1U);
            if ((rp_flags & 1U) == 0U) {
              obj.priority = (self_team != 0 ? 79 : 80) - 1;
              opp.priority = (opp_team != 0 ? 79 : 80) + 1;
            } else {
              obj.priority = (self_team != 0 ? 79 : 80) + 1;
              opp.priority = (opp_team != 0 ? 79 : 80) - 1;
            }
            const int32_t dx = static_cast<int32_t>(blk.i16(4)) * 0x10000;
            const int32_t dy = static_cast<int32_t>(blk.i16(6)) * 0x10000;
            opp.x.raw = (obj.facing == 0) ? (obj.x.raw + dx) : (obj.x.raw - dx);
            opp.facing = ((obj.facing == 0) ? ((rp_flags & 4U) ? 0 : 1) : ((rp_flags & 4U) ? 1 : 0));
            opp.y.raw = obj.y.raw + dy;
            detail::clear_object_boxes(obj);
            if (opp.actor_subtype == ActorSubtype::Fighter) {
              const PlayerData* opp_pd = detail::select_player(opp, assets);
              if (blk.raw[2] != 0U && opp_pd && blk.raw[2] < opp_pd->hit_junctions.size()) {
                opp.pending_action = opp_pd->hit_junctions[blk.raw[2]].hit_junction;
              }
              opp.hitstop = 0;
              ext.slots[static_cast<size_t>(obj.owner_slot_idx)].throw_lock_flags = 0;
              opp.combat_flags = (opp.combat_flags & ~5U) | 10U;
            }
          }
        }
        obj.step += 1;
        break;
      }

      case Opcode::GC: {
        if (obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
          PlayerSlot& self_slot = state.players[static_cast<size_t>(obj.owner_slot_idx)];
          const PlayerData* self_pd = assets.players[static_cast<size_t>(obj.owner_slot_idx)];
          if (self_pd) {
            if (blk.i16(2) != 0) CombatEngine::apply_hp_delta(self_slot, *self_pd, blk.i16(2));
            CombatEngine::apply_sp_delta(self_slot, *self_pd, blk.i16(4));
          }
          auto& self_ext = ext.slots[static_cast<size_t>(obj.owner_slot_idx)];
          const int32_t target_opp_idx =
              (self_ext.locked_opp_obj_idx >= 0) ? self_ext.locked_opp_obj_idx
                                                 : ((self_slot.nearest_opp_slot >= 0 &&
                                                     self_slot.nearest_opp_slot < kMaxPlayerSlots)
                                                        ? state.players[static_cast<size_t>(self_slot.nearest_opp_slot)].main_obj_idx
                                                        : -1);
          if (target_opp_idx >= 0 && target_opp_idx < kMaxObjects) {
            const int32_t opp_slot_idx = state.objects[static_cast<size_t>(target_opp_idx)].owner_slot_idx;
            if (opp_slot_idx >= 0 && opp_slot_idx < kMaxPlayerSlots) {
              PlayerSlot& opp_slot = state.players[static_cast<size_t>(opp_slot_idx)];
              const PlayerData* opp_pd = assets.players[static_cast<size_t>(opp_slot_idx)];
              if (opp_pd) {
                if (blk.i16(6) != 0) CombatEngine::apply_hp_delta(opp_slot, *opp_pd, blk.i16(6));
                CombatEngine::apply_sp_delta(opp_slot, *opp_pd, blk.i16(8));
              }
            }
          }
        }
        obj.step += 1;
        break;
      }

      case Opcode::DB: {
        const bool invert = (blk.raw[1] & 1U) != 0U;
        if ((blk.raw[1] & 2U) == 0U && obj.owner_slot_idx >= 0 &&
            obj.owner_slot_idx < kMaxPlayerSlots) {
          const int32_t s = obj.owner_slot_idx;
          const uint32_t inp = state.input.at(s, 0);
          const PlayerData* pd = assets.players[static_cast<size_t>(s)];
          const uint8_t cflags = pd ? pd->settings.flags : 0U;
          const bool take = CommandRecognizer::eval_basic_divergence(
              blk, inp, obj.y.raw, obj.floor_y.raw, obj.facing, cflags);
          if (take && blk.u16(2) != 0U) {
            jump_to_skill(obj, *bank, blk.u16(2), blk.raw[4]);
            break;
          }
        } else if (invert && blk.u16(2) != 0U) {
          jump_to_skill(obj, *bank, blk.u16(2), blk.raw[4]);
          break;
        }
        obj.step += 1;
        break;
      }

      case Opcode::R: {
        obj.reaction_block_index = obj.step;
        obj.step += 1;
        break;
      }

      case Opcode::FA: {
        const size_t slot_id = blk.raw[9];
        const bool valid_box = (blk.i16(5) != 0 && blk.i16(7) != 0);
        if (slot_id < kMaxBoxesPerObject) {
          obj.fa_block_indices[slot_id] = valid_box ? obj.step : -1;
        }
        if (valid_box && obj.actor_subtype == ActorSubtype::Fighter &&
            obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
          state.players[static_cast<size_t>(obj.owner_slot_idx)].hit_confirm_state =
              (blk.raw[10] & 1U) ? 1 : 0;
          if ((blk.raw[10] & 2U) != 0U) {
            obj.combat_flags &= ~0x10U;
          }
        }
        obj.step += 1;
        break;
      }

      case Opcode::FD: {
        const size_t slot_id = blk.raw[9];
        const bool valid_box = (blk.i16(5) != 0 && blk.i16(7) != 0);
        if (slot_id < kMaxBoxesPerObject) {
          obj.fd_block_indices[slot_id] = valid_box ? obj.step : -1;
        }
        obj.step += 1;
        break;
      }

      case Opcode::PS: {
        if (obj.actor_subtype == ActorSubtype::Fighter && blk.raw[1] != 0U &&
            obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
          const int32_t s = obj.owner_slot_idx;
          obj.hitstop += static_cast<int32_t>(blk.raw[1]);
          ext.slots[static_cast<size_t>(s)].freeze_input_active = 1;
          ext.slots[static_cast<size_t>(s)].frozen_input_mask = state.input.at(s, 0);
          for (int32_t i = 0; i < kMaxObjects; ++i) {
            Object& sub = state.objects[static_cast<size_t>(i)];
            if (sub.type == ObjectType::ScriptActor && sub.owner_slot_idx == s &&
                (sub.obj_flags & 0x20000000U) != 0U) {
              sub.hitstop += static_cast<int32_t>(blk.raw[1]);
            }
          }
        }
        if (blk.raw[2] != 0U) {
          for (int32_t s = 0; s < kMaxPlayerSlots; ++s) {
            if (s == obj.owner_slot_idx || !state.players[static_cast<size_t>(s)].loaded) continue;
            const int32_t main_idx = state.players[static_cast<size_t>(s)].main_obj_idx;
            if (main_idx < 0 || main_idx >= kMaxObjects) continue;
            state.objects[static_cast<size_t>(main_idx)].hitstop += static_cast<int32_t>(blk.raw[2]);
            ext.slots[static_cast<size_t>(s)].freeze_input_active = 1;
            ext.slots[static_cast<size_t>(s)].frozen_input_mask = state.input.at(s, 0);
            for (int32_t i = 0; i < kMaxObjects; ++i) {
              Object& sub = state.objects[static_cast<size_t>(i)];
              if (sub.type == ObjectType::ScriptActor && sub.owner_slot_idx == s &&
                  (sub.obj_flags & 0x20000000U) != 0U) {
                sub.hitstop += static_cast<int32_t>(blk.raw[2]);
              }
            }
          }
        }
        obj.step += 1;
        break;
      }

      case Opcode::C: {
        if (obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
          auto& cw = state.players[static_cast<size_t>(obj.owner_slot_idx)].cancel_window;
          for (size_t i = 0; i < 6; ++i) {
            cw[i] = blk.raw[i];
          }
        }
        obj.step += 1;
        break;
      }

      case Opcode::V: {
        int16_t* dst = resolve_var_ptr(state, obj, blk.raw[4]);
        const int32_t rhs = read_var_rhs(state, obj, blk);
        const uint8_t op_byte = blk.raw[5];
        if (dst) {
          const uint8_t write_mode = static_cast<uint8_t>(op_byte & 3U);
          if (write_mode == 1U) {
            *dst = static_cast<int16_t>(rhs);
          } else if (write_mode == 2U) {
            const int32_t sum = static_cast<int32_t>(*dst) + static_cast<int32_t>(static_cast<int16_t>(rhs));
            *dst = static_cast<int16_t>(std::clamp<int32_t>(sum, -30000, 30000));
          }
          const int16_t cmp_val = blk.i16(9);
          const uint8_t cmp_mode = static_cast<uint8_t>((op_byte >> 2U) & 3U);
          bool matched = false;
          if (cmp_mode == 1U) matched = (*dst == cmp_val);
          else if (cmp_mode == 2U) matched = (*dst > cmp_val);
          else if (cmp_mode == 3U) matched = (*dst < cmp_val);
          if (matched && blk.u16(1) != 0U) {
            jump_to_skill(obj, *bank, blk.u16(1), blk.raw[3]);
            break;
          }
        }
        obj.step += 1;
        break;
      }

      case Opcode::Rnd: {
        const int32_t r = state.rng.next();
        const int32_t mod = static_cast<int32_t>(blk.u16(1)) + 1;
        const int32_t thresh = static_cast<int32_t>(blk.u16(3));
        const uint16_t tgt = blk.u16(6);
        if ((r % mod) > thresh && tgt != 0U) {
          jump_to_skill(obj, *bank, tgt, blk.raw[8]);
          break;
        }
        obj.step += 1;
        break;
      }

      case Opcode::COLOR: {
        obj.blend_mode = static_cast<int32_t>(blk.raw[1]);
        obj.tint_rgba[0] = static_cast<int32_t>(blk.i8(2));
        obj.tint_rgba[1] = static_cast<int32_t>(blk.i8(3));
        obj.tint_rgba[2] = static_cast<int32_t>(blk.i8(4));
        obj.tint_rgba[3] = (obj.blend_mode == 4) ? static_cast<int32_t>(blk.i8(5)) : 0;
        obj.step += 1;
        break;
      }

      case Opcode::COM: {
        if (obj.owner_slot_idx >= 0 && obj.owner_slot_idx < kMaxPlayerSlots) {
          if (CommandRecognizer::match_inline_com(blk, state.input, obj.owner_slot_idx) &&
              blk.u16(1) != 0U) {
            jump_to_skill(obj, *bank, blk.u16(1), blk.raw[3]);
            break;
          }
        }
        obj.step += 1;
        break;
      }

      case Opcode::AI: {
        const bool turn_off = (blk.raw[3] == 0U || blk.raw[4] == 0U);
        if (obj.afterimage_slot == 0U) {
          if (!turn_off) {
            for (uint8_t s = 1; s <= kMaxAfterimages; ++s) {
              if (!state.afterimages[s].active) {
                obj.afterimage_slot = s;
                break;
              }
            }
          }
        } else if (turn_off) {
          const uint8_t old_slot = obj.afterimage_slot;
          if (old_slot <= kMaxAfterimages) {
            state.afterimages[old_slot].active = false;
            state.afterimages[old_slot].owner_obj_idx = -1;
            ext.afterimages[old_slot] = detail::AfterimageRuntime{};
          }
          obj.afterimage_slot = 0U;
          obj.step += 1;
          break;
        }

        if (obj.afterimage_slot != 0U && obj.afterimage_slot <= kMaxAfterimages) {
          AfterimageTrail& trail = state.afterimages[obj.afterimage_slot];
          trail.active = true;
          trail.owner_obj_idx = obj_idx;
          trail.num = blk.raw[3];
          trail.time = blk.raw[4];
          trail.color_opt = blk.raw[5];
          trail.fade_type = blk.raw[6];
          trail.rgba = {blk.i8(7), blk.i8(8), blk.i8(9), blk.i8(10)};
          ext.afterimages[obj.afterimage_slot] = detail::AfterimageRuntime{};
        }
        obj.step += 1;
        break;
      }

      case Opcode::Settings:
      default:
        obj.step += 1;
        break;
    }
  }
  return true;
}

}  // namespace fm2k
