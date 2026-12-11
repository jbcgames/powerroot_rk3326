#include "fm2k/combat.hpp"
#include "fm2k/formats.hpp"
#include "fm2k/types.hpp"
#include "fm2k/vm.hpp"
#include "fm2k/audio.hpp"

#include <algorithm>
#include <cstdint>

namespace fm2k::app_detail {

struct KgtSlotPos {
  int32_t x = 0;
  int32_t y = 0;
  int32_t step_x = 0;
  int32_t step_y = 0;
};

struct DemoSpawnInfo {
  int32_t duration_ticks = 0;
  bool skippable = true;
};

static bool skill_has_opcode_i(const CommonBank& bank, size_t skill_idx) {
  if (skill_idx >= bank.skills.size()) return false;
  const uint16_t sb = bank.skills[skill_idx].start_block;
  const uint16_t eb = (skill_idx + 1U < bank.skills.size())
                          ? bank.skills[skill_idx + 1U].start_block
                          : static_cast<uint16_t>(bank.blocks.size());
  for (uint16_t b = sb; b < eb && b < bank.blocks.size(); ++b) {
    if (bank.blocks[b].opcode() == Opcode::I) {
      return true;
    }
  }
  return false;
}

static void reset_object_for_alloc(Object& o) {
  o = Object{};
  o.fa_block_indices.fill(-1);
  o.fd_block_indices.fill(-1);
  o.reaction_block_index = -1;
  o.parent_obj_idx = -1;
}

void clear_scene_objects(SimState& state, bool clear_players) {
  for (auto& o : state.objects) {
    reset_object_for_alloc(o);
  }
  for (auto& ai : state.afterimages) {
    ai = AfterimageTrail{};
  }
  state.shake[0] = ShakeState{};
  state.shake[1] = ShakeState{};
  state.sorted_render_order.clear();
  state.tick_count = 0;
  state.cam_x = 320;
  state.cam_y = 0;
  state.paused = false;
  if (clear_players) {
    for (auto& p : state.players) {
      p = PlayerSlot{};
    }
  }
}

KgtSlotPos kgt_pos_of(const KgtData& kgt, uint16_t skill_id) {
  KgtSlotPos pos{};
  if (skill_id == 0U || skill_id >= kgt.bank.skills.size()) return pos;
  const uint16_t sb = kgt.bank.skills[skill_id].start_block;
  if (sb < kgt.bank.blocks.size()) {
    const CodeBlock& b = kgt.bank.blocks[sb];
    pos.x = static_cast<int32_t>(b.i16(1));
    pos.y = static_cast<int32_t>(b.i16(3));
    pos.step_x = static_cast<int32_t>(b.i8(5));
    pos.step_y = static_cast<int32_t>(b.i8(6));
  }
  return pos;
}

int32_t spawn_kgt_skill(
    SimState& state,
    const KgtData& kgt,
    uint16_t skill_id,
    int32_t priority,
    int32_t x_px,
    int32_t y_px,
    int32_t tag) {
  if (skill_id == 0U || skill_id >= kgt.bank.skills.size()) return -1;
  const int32_t idx = ScriptVM::alloc_object(state);
  Object& o = state.objects[static_cast<size_t>(idx)];
  o.type = ObjectType::ScriptActor;
  o.priority = std::clamp<int32_t>(priority, 0, 127);
  o.x = Fixed16_16::from_int(x_px);
  o.y = Fixed16_16::from_int(y_px);
  o.img_id = -1;
  o.actor_subtype = ActorSubtype::KgtHud;
  o.action_id = static_cast<int32_t>(skill_id);
  o.step = static_cast<int32_t>(kgt.bank.skills[skill_id].start_block);
  o.generic_state = tag;
  return idx;
}

DemoSpawnInfo spawn_demo_scene(SimState& state, const DemoData& demo, IAudioMixer* audio) {
  DemoSpawnInfo info{};
  info.duration_ticks = static_cast<int32_t>(demo.time_limit);
  info.skippable = demo.skip_with_input;

  bool after_player_layer = false;
  for (size_t i = 1; i < demo.bank.skills.size(); ++i) {
    const SkillRecord& sk = demo.bank.skills[i];
    if (sk.type == 3U) {
      after_player_layer = true;
    }
    if (sk.name.empty() || !skill_has_opcode_i(demo.bank, i)) continue;
    const int32_t prio = after_player_layer ? 100 : 12;
    const int32_t idx = ScriptVM::alloc_object(state);
    Object& o = state.objects[static_cast<size_t>(idx)];
    o.type = ObjectType::ScriptActor;
    o.priority = prio;
    o.x = Fixed16_16::from_int(0);
    o.y = Fixed16_16::from_int(0);
    o.img_id = -1;
    o.actor_subtype = ActorSubtype::Demo;
    o.action_id = static_cast<int32_t>(i);
    o.step = static_cast<int32_t>(sk.start_block);
  }

  if (audio) {
    if (demo.bgm_sound_index < demo.bank.sounds.size() &&
        demo.bank.sounds[demo.bgm_sound_index].byte_size > 0U) {
      audio->play_bgm(demo.bank.sounds[demo.bgm_sound_index]);
    } else {
      audio->stop_bgm();
    }
  }
  ScriptVM::rebuild_render_order(state);
  return info;
}

void spawn_stage_scene(SimState& state, const StageData& stage, IAudioMixer* audio) {
  bool after_player_layer = false;
  for (size_t i = 1; i < stage.bank.skills.size(); ++i) {
    const SkillRecord& sk = stage.bank.skills[i];
    if (sk.type == 3U) {
      after_player_layer = true;
    }
    if (sk.name.empty() || !skill_has_opcode_i(stage.bank, i)) continue;
    const int32_t prio = after_player_layer ? 100 : 12;
    const int32_t idx = ScriptVM::alloc_object(state);
    Object& o = state.objects[static_cast<size_t>(idx)];
    o.type = ObjectType::ScriptActor;
    o.priority = prio;
    o.x = Fixed16_16::from_int(0);
    o.y = Fixed16_16::from_int(0);
    o.img_id = -1;
    o.actor_subtype = ActorSubtype::Stage;
    o.action_id = static_cast<int32_t>(i);
    o.step = static_cast<int32_t>(sk.start_block);
  }

  if (audio) {
    if (stage.bgm_sound_index < stage.bank.sounds.size() &&
        stage.bank.sounds[stage.bgm_sound_index].byte_size > 0U) {
      audio->play_bgm(stage.bank.sounds[stage.bgm_sound_index]);
    } else {
      audio->stop_bgm();
    }
  }
}

void trigger_bank_sfx(
    IAudioMixer* audio,
    const MatchAssets& assets,
    ActorSubtype subtype,
    int32_t slot,
    uint16_t sound_idx) {
  if (!audio) return;
  const CommonBank* bank = nullptr;
  switch (subtype) {
    case ActorSubtype::Fighter:
    case ActorSubtype::SubObject:
    case ActorSubtype::OverlayChild:
      if (slot >= 0 && slot < kMaxPlayerSlots && assets.players[static_cast<size_t>(slot)]) {
        bank = &assets.players[static_cast<size_t>(slot)]->bank;
      }
      break;
    case ActorSubtype::KgtHud:
      bank = assets.kgt ? &assets.kgt->bank : nullptr;
      break;
    case ActorSubtype::Demo:
      bank = assets.demo ? &assets.demo->bank : nullptr;
      break;
    case ActorSubtype::Stage:
      bank = assets.stage ? &assets.stage->bank : nullptr;
      break;
  }
  if (sound_idx == 0U) {
    audio->stop_bgm();
    return;
  }
  if (!bank || sound_idx >= bank->sounds.size()) return;
  const WavStreamRef& wav = bank->sounds[sound_idx];
  if (wav.byte_size > 0U) {
    const uint32_t uid = (static_cast<uint32_t>(subtype) << 16U) |
                         (static_cast<uint32_t>(slot & 0xff) << 8U) |
                         static_cast<uint32_t>(sound_idx);
    audio->play_sfx(wav, uid);
  }
}

}  // namespace fm2k::app_detail
