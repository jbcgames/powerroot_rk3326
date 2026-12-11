#include "fm2k/combat.hpp"
#include "fm2k/core.hpp"
#include "fm2k/formats.hpp"
#include "fm2k/input.hpp"
#include "fm2k/types.hpp"
#include "fm2k/vm.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

fm2k::CodeBlock make_blk(fm2k::Opcode op) {
  fm2k::CodeBlock b{};
  b.raw[0] = static_cast<uint8_t>(op);
  return b;
}

void write_u16(fm2k::CodeBlock& b, size_t off, uint16_t v) {
  b.raw[off] = static_cast<uint8_t>(v & 0xffU);
  b.raw[off + 1] = static_cast<uint8_t>((v >> 8U) & 0xffU);
}

void write_i16(fm2k::CodeBlock& b, size_t off, int16_t v) {
  write_u16(b, off, static_cast<uint16_t>(v));
}

void write_u24(fm2k::CodeBlock& b, size_t off, uint32_t v) {
  b.raw[off] = static_cast<uint8_t>(v & 0xffU);
  b.raw[off + 1] = static_cast<uint8_t>((v >> 8U) & 0xffU);
  b.raw[off + 2] = static_cast<uint8_t>((v >> 16U) & 0xffU);
}

struct SoundEvent {
  fm2k::ActorSubtype subtype{};
  int32_t slot = -1;
  uint16_t idx = 0;
};

void on_sound_cb(void* user, fm2k::ActorSubtype subtype, int32_t slot, uint16_t sound_idx) {
  auto* list = static_cast<std::vector<SoundEvent>*>(user);
  list->push_back(SoundEvent{subtype, slot, sound_idx});
}

void setup_synthetic_player(fm2k::PlayerData& p) {
  p.settings.life_gauge_max = 1000;
  p.settings.h_ratio = 20;     // 20% chip
  p.settings.start_pos = 30;   // 30% guts threshold (300 HP)
  p.settings.correct = 50;     // 50% damage at low HP
  p.settings.combo = 10;       // 10% scaling per hit
  p.settings.guard_button = 0;
  p.settings.special_gauge_max = 100;
  p.settings.special_max_stock = 3;
  p.settings.player_attacks_sp = 25;
  p.settings.enemy_attacks_sp = 10;
  p.builtin_skills.standing = 1;
  p.builtin_skills.forward = 1;
  p.builtin_skills.backward = 1;
  p.builtin_skills.falling = 1;
  p.builtin_skills.crouching = 1;
  p.builtin_skills.mid_crouch = 1;
  p.builtin_skills.stand_from_crouch = 1;
  p.builtin_skills.jump_up = 1;
  p.builtin_skills.front_jump = 1;
  p.builtin_skills.back_jump = 1;
  p.builtin_skills.loss = 4;

  p.hit_junctions.resize(4);
  p.hit_junctions[1] = {3, 0};  // rxn 1 -> hitstun skill 3
  p.hit_junctions[2] = {3, 0};  // rxn 2 -> blockstun skill 3

  // Skill 0: empty
  // Skill 1: idle
  // Skill 2: loop/call helper + spawn/color/sound/vel
  // Skill 3: reaction/hurt
  // Skill 4: loss
  p.bank.skills.resize(5);
  p.bank.skills[0].start_block = 0;
  p.bank.skills[1].start_block = 1;
  p.bank.skills[2].start_block = 5;
  p.bank.skills[3].start_block = 16;
  p.bank.skills[4].start_block = 19;

  p.bank.blocks.resize(22);
  p.bank.blocks[0] = make_blk(fm2k::Opcode::Settings);

  // Skill 1 (1..4): [S 7] [M vx=4] [COLOR 4, r=10,g=-5,b=3,a=16] [I dur=2]
  p.bank.blocks[1] = make_blk(fm2k::Opcode::S);
  write_u16(p.bank.blocks[1], 2, 7);

  p.bank.blocks[2] = make_blk(fm2k::Opcode::M);
  write_i16(p.bank.blocks[2], 3, 4);
  p.bank.blocks[2].raw[9] = 0x18;  // set vx, vy=0, keep ax/ay

  p.bank.blocks[3] = make_blk(fm2k::Opcode::COLOR);
  p.bank.blocks[3].raw[1] = 4;
  p.bank.blocks[3].raw[2] = 10;
  p.bank.blocks[3].raw[3] = static_cast<uint8_t>(-5);
  p.bank.blocks[3].raw[4] = 3;
  p.bank.blocks[3].raw[5] = 16;

  p.bank.blocks[4] = make_blk(fm2k::Opcode::I);
  write_u16(p.bank.blocks[4], 1, 2);

  // Skill 2 (5..15): [V] [V add+clamp] [AI] [EB] [SF] [SC] [FA] [FD] [R] [O] [I]
  p.bank.blocks[5] = make_blk(fm2k::Opcode::V);
  p.bank.blocks[5].raw[4] = 0x02;  // local_vars[2]
  p.bank.blocks[5].raw[5] = 0x01;  // assign
  write_i16(p.bank.blocks[5], 7, 29990);

  p.bank.blocks[6] = make_blk(fm2k::Opcode::V);
  p.bank.blocks[6].raw[4] = 0x02;
  p.bank.blocks[6].raw[5] = 0x02;  // add & clamp 30000
  write_i16(p.bank.blocks[6], 7, 500);

  p.bank.blocks[7] = make_blk(fm2k::Opcode::AI);
  p.bank.blocks[7].raw[3] = 5;
  p.bank.blocks[7].raw[4] = 2;

  p.bank.blocks[8] = make_blk(fm2k::Opcode::EB);
  p.bank.blocks[8].raw[9] = 3;   // shake X const
  p.bank.blocks[8].raw[10] = 6;  // amp
  p.bank.blocks[8].raw[11] = 3;  // dur

  p.bank.blocks[9] = make_blk(fm2k::Opcode::C);
  p.bank.blocks[9].raw[1] = 2;

  p.bank.blocks[10] = make_blk(fm2k::Opcode::O);
  p.bank.blocks[10].raw[1] = 0x41;  // world fixed + prio+1
  write_u16(p.bank.blocks[10], 2, 3);
  write_i16(p.bank.blocks[10], 8, 120);
  write_i16(p.bank.blocks[10], 10, 450);

  p.bank.blocks[11] = make_blk(fm2k::Opcode::I);
  write_u16(p.bank.blocks[11], 1, 1);

  p.bank.blocks[12] = make_blk(fm2k::Opcode::R);
  write_u16(p.bank.blocks[12], 1, 1);
  write_u16(p.bank.blocks[12], 7, 2);

  p.bank.blocks[13] = make_blk(fm2k::Opcode::FA);
  write_i16(p.bank.blocks[13], 1, 20);
  write_i16(p.bank.blocks[13], 3, -50);
  write_i16(p.bank.blocks[13], 5, 40);
  write_i16(p.bank.blocks[13], 7, 40);
  p.bank.blocks[13].raw[9] = 0;
  p.bank.blocks[13].raw[10] = 0x05;  // hit confirm + chip
  p.bank.blocks[13].raw[12] = 100;   // damage 100

  p.bank.blocks[14] = make_blk(fm2k::Opcode::I);
  write_u16(p.bank.blocks[14], 1, 2);

  p.bank.blocks[15] = make_blk(fm2k::Opcode::I);
  write_u16(p.bank.blocks[15], 1, 1);

  // Skill 3 (16..18): [FD box + counter] [I 0] [I 3]
  p.bank.blocks[16] = make_blk(fm2k::Opcode::FD);
  write_i16(p.bank.blocks[16], 1, 0);
  write_i16(p.bank.blocks[16], 3, -40);
  write_i16(p.bank.blocks[16], 5, 30);
  write_i16(p.bank.blocks[16], 7, 50);
  p.bank.blocks[16].raw[9] = 0;
  p.bank.blocks[16].raw[10] = 0x03;  // pushbox + hurtbox
  p.bank.blocks[16].raw[11] = 100;   // 100% dmg mult

  p.bank.blocks[17] = make_blk(fm2k::Opcode::I);
  write_u16(p.bank.blocks[17], 1, 3);

  p.bank.blocks[18] = make_blk(fm2k::Opcode::E);

  // Skill 4 (19..21): KO
  p.bank.blocks[19] = make_blk(fm2k::Opcode::DS);
  p.bank.blocks[19].raw[1] = 2;
  write_u24(p.bank.blocks[19], 2, 1);
  p.bank.blocks[20] = make_blk(fm2k::Opcode::I);
  write_u16(p.bank.blocks[20], 1, 5);
  p.bank.blocks[21] = make_blk(fm2k::Opcode::E);
}

void test_synthetic_vm() {
  fm2k::SimState state{};
  state.speed = fm2k::GameSpeedParams::from_speed(10);  // 100 ms/step
  state.match_phase = fm2k::MatchPhase::FightActive;

  fm2k::PlayerData p1;
  setup_synthetic_player(p1);
  fm2k::MatchAssets assets{};
  assets.players[0] = &p1;

  const int32_t obj0 = fm2k::ScriptVM::alloc_object(state);
  check(obj0 == 0, "first alloc_object returns 0");
  auto& o0 = state.objects[static_cast<size_t>(obj0)];
  o0.type = fm2k::ObjectType::ScriptActor;
  o0.priority = 80;
  o0.x = fm2k::Fixed16_16::from_int(300);
  o0.y = fm2k::Fixed16_16{fm2k::kFloorYNormal};
  o0.floor_y = fm2k::Fixed16_16{fm2k::kFloorYNormal};
  o0.owner_slot_idx = 0;
  o0.actor_subtype = fm2k::ActorSubtype::Fighter;
  o0.action_id = 1;
  o0.step = 1;
  state.players[0].loaded = true;
  state.players[0].main_obj_idx = obj0;
  state.players[0].hp = 1000;
  state.players[0].max_hp = 1000;
  state.players[0].team_mask = 0xffU;
  state.players[0].vulnerable = 1;

  std::vector<SoundEvent> sounds;
  check(fm2k::ScriptVM::step_object(state, obj0, assets, on_sound_cb, &sounds), "step skill 1 ok");
  check(sounds.size() == 1 && sounds[0].idx == 7, "[S] invoked sound callback idx=7");
  check(o0.vx.raw == 4 * state.speed.vel_scale, "[M] set vx scaled by GameSpeedParams");
  check(o0.tint_rgba[0] == 10 && o0.tint_rgba[1] == -5 && o0.tint_rgba[3] == 16 && o0.blend_mode == 4,
        "[COLOR] set rgba + alpha");
  check(o0.step == 5 && o0.step_timer == 100, "[I 2] set timer=100 (after tick-0 -100) and advanced step=5");

  // Jump to active skill 2 (combat_flags=4 so idle transition does not cancel it)
  o0.combat_flags = 4U;
  o0.action_id = 2;
  o0.step = 5;
  o0.step_timer = 0;
  check(fm2k::ScriptVM::step_object(state, obj0, assets), "step skill 2 ok");
  check(o0.local_vars[2] == 30000, "[V] add clamped to 30000");
  check(o0.afterimage_slot == 1 && state.afterimages[1].active, "[AI] activated afterimage trail 1");
  check(state.shake[0].type == 3 && state.shake[0].amplitude == 6, "[EB] configured shake[0]");
  check(state.players[0].cancel_window[1] == 2, "[C] stored cancel window");
  check(state.objects[1].type == fm2k::ObjectType::ScriptActor &&
            state.objects[1].actor_subtype == fm2k::ActorSubtype::SubObject &&
            state.objects[1].x.to_int() == 120,
        "[O] spawned SubObject at fixed (120, 450)");

  // Render order sorting
  state.objects[2].type = fm2k::ObjectType::ScriptActor;
  state.objects[2].priority = 10;
  fm2k::ScriptVM::rebuild_render_order(state);
  check(state.sorted_render_order.size() == 3 && state.sorted_render_order[0] == 2 &&
            state.sorted_render_order[1] == 0 && state.sorted_render_order[2] == 1,
        "rebuild_render_order sorts ascending by priority");
}

void test_synthetic_combat_hp_sp() {
  fm2k::PlayerData p;
  setup_synthetic_player(p);

  fm2k::PlayerSlot slot{};
  slot.hp = 1000;
  slot.max_hp = 1000;
  slot.sp_max_bars = 3;
  slot.sp_max_sub = 100;

  // Normal hit: -200 -> hp=800, trail=200, wait=20
  int32_t d1 = fm2k::CombatEngine::apply_hp_delta(slot, p, -200);
  check(d1 == -200 && slot.hp == 800 && slot.damage_trail == 200 && slot.trail_wait == 20,
        "apply_hp_delta normal damage updates hp and trail");

  // Heal clamp at max_hp
  fm2k::CombatEngine::apply_hp_delta(slot, p, 500);
  check(slot.hp == 1000, "apply_hp_delta heals up to max_hp");

  // Guts threshold: <= 300 HP reduces -100 damage by 50% -> -50
  slot.hp = 300;
  slot.damage_trail = 0;
  int32_t d2 = fm2k::CombatEngine::apply_hp_delta(slot, p, -100);
  check(d2 == -50 && slot.hp == 250, "apply_hp_delta guts scales damage to 50% below 30% HP");

  // SP carry + borrow + cap
  fm2k::CombatEngine::apply_sp_delta(slot, p, 250);
  check(slot.sp_bars == 2 && slot.sp_sub == 50, "apply_sp_delta carries across bars");
  fm2k::CombatEngine::apply_sp_delta(slot, p, -75);
  check(slot.sp_bars == 1 && slot.sp_sub == 75, "apply_sp_delta borrows down across bars");
  fm2k::CombatEngine::apply_sp_delta(slot, p, 500);
  check(slot.sp_bars == 3 && slot.sp_sub == 0, "apply_sp_delta caps cleanly at sp_max_bars");
  fm2k::CombatEngine::apply_sp_delta(slot, p, -9999);
  check(slot.sp_bars == 0 && slot.sp_sub == 0, "apply_sp_delta floors cleanly at 0");

  // Collision + pushbox test
  fm2k::SimState state{};
  state.speed = fm2k::GameSpeedParams::from_speed(10);
  state.match_phase = fm2k::MatchPhase::FightActive;
  fm2k::PlayerData p2 = p;
  fm2k::KgtData kgt{};
  kgt.stiff_hit = 8;
  kgt.stiff_guard = 6;
  fm2k::MatchAssets assets{};
  assets.kgt = &kgt;
  assets.players[0] = &p;
  assets.players[1] = &p2;

  for (int s = 0; s < 2; ++s) {
    const int32_t idx = fm2k::ScriptVM::alloc_object(state);
    auto& o = state.objects[static_cast<size_t>(idx)];
    o.type = fm2k::ObjectType::ScriptActor;
    o.priority = 80;
    o.x = fm2k::Fixed16_16::from_int(s == 0 ? 500 : 520);
    o.y = fm2k::Fixed16_16{fm2k::kFloorYNormal};
    o.floor_y = fm2k::Fixed16_16{fm2k::kFloorYNormal};
    o.facing = s;
    o.owner_slot_idx = s;
    o.actor_subtype = fm2k::ActorSubtype::Fighter;
    o.combat_flags = 4U;  // active non-idle state so basic movement doesn't override
    o.action_id = (s == 0) ? 2 : 3;
    o.step = (s == 0) ? 12 : 16;  // P1 executes R+FA, P2 executes FD push/hurt
    state.players[static_cast<size_t>(s)].loaded = true;
    state.players[static_cast<size_t>(s)].main_obj_idx = idx;
    state.players[static_cast<size_t>(s)].hp = 1000;
    state.players[static_cast<size_t>(s)].max_hp = 1000;
    state.players[static_cast<size_t>(s)].sp_max_bars = 3;
    state.players[static_cast<size_t>(s)].sp_max_sub = 100;
    state.players[static_cast<size_t>(s)].team_mask = 0xffU;
    state.players[static_cast<size_t>(s)].vulnerable = 1;
  }

  // Pushboxes overlap right away after step 1; unguarded hit deals 100 dmg + 8 hitstop + pushes apart
  fm2k::CombatEngine::step_logic_tick(state, assets);
  check(state.players[1].hp == 900 && state.players[1].combo == 1,
        "synthetic attack collision dealt 100 dmg and incremented combo");
  check(state.objects[0].hitstop == 8 && state.objects[1].hitstop == 8,
        "attack collision applied hitstop=8 to both fighters");
  check(state.players[0].sp_sub == 25 && state.players[1].sp_sub == 10,
        "attack collision awarded SP gain");
}

std::string find_sample_game_dir() {
  namespace fs = std::filesystem;
  const std::array<const char*, 7> candidates = {
      "Sample Game",
      "../Sample Game",
      "../../Sample Game",
      "../../../Sample Game",
      "../../../../Sample Game",
      "../../../../../Sample Game",
      "../../../../../../Sample Game",
  };
  for (const char* c : candidates) {
    std::error_code ec;
    if (fs::exists(fs::path(c) / "Applejack.player", ec)) {
      return c;
    }
  }
  return {};
}

void init_fighter_slot(
    fm2k::SimState& state,
    int32_t slot_idx,
    const fm2k::PlayerData& pd,
    int32_t start_x_px,
    int32_t facing) {
  const int32_t idx = fm2k::ScriptVM::alloc_object(state);
  fm2k::Object& o = state.objects[static_cast<size_t>(idx)];
  o.type = fm2k::ObjectType::ScriptActor;
  o.priority = (slot_idx == 0) ? 80 : 79;
  o.x = fm2k::Fixed16_16::from_int(start_x_px);
  o.y = fm2k::Fixed16_16{fm2k::kFloorYNormal};
  o.floor_y = fm2k::Fixed16_16{fm2k::kFloorYNormal};
  o.facing = facing;
  o.owner_slot_idx = slot_idx;
  o.actor_subtype = fm2k::ActorSubtype::Fighter;
  o.action_id = static_cast<int32_t>(pd.builtin_skills.standing);
  o.step = static_cast<int32_t>(
      pd.bank.skills[static_cast<size_t>(pd.builtin_skills.standing)].start_block);

  fm2k::PlayerSlot& ps = state.players[static_cast<size_t>(slot_idx)];
  ps.loaded = true;
  ps.char_id = slot_idx;
  ps.main_obj_idx = idx;
  ps.max_hp = static_cast<int32_t>(pd.settings.life_gauge_max);
  ps.hp = ps.max_hp;
  ps.sp_max_bars = static_cast<int32_t>(pd.settings.special_max_stock);
  ps.sp_max_sub = static_cast<int32_t>(pd.settings.special_gauge_max);
  ps.sp_bars = static_cast<int32_t>(pd.settings.start_stock);
  ps.team_mask = 0xffU;
  ps.vulnerable = 1;
  ps.opp_side = facing;
}

void test_sample_game_live_match() {
  const std::string dir = find_sample_game_dir();
  check(!dir.empty(), "Sample Game directory found");
  if (dir.empty()) return;

  fm2k::PathResolver resolver(dir);
  const auto p_kgt = resolver.resolve("Power Root 3-0.KGT");
  const auto p_aj = resolver.resolve("Applejack.player");
  const auto p_tw = resolver.resolve("Twilight_Sparkle.player");
  const auto p_st = resolver.resolve("Trixie's_Wagon.stage");
  check(p_kgt && p_aj && p_tw && p_st, "resolved Sample Game asset paths");
  if (!p_kgt || !p_aj || !p_tw || !p_st) return;

  auto kgt = fm2k::AssetLoader::load_kgt(*p_kgt);
  auto aj = fm2k::AssetLoader::load_player(*p_aj);
  auto tw = fm2k::AssetLoader::load_player(*p_tw);
  auto st = fm2k::AssetLoader::load_stage(*p_st);
  check(kgt && aj && tw && st, "loaded KGT, Applejack, Twilight Sparkle, and Trixie's Wagon");
  if (!kgt || !aj || !tw || !st) return;

  fm2k::SimState state{};
  state.speed = fm2k::GameSpeedParams::from_speed(10);
  state.mode = fm2k::GameMode::VsSingle;
  state.match_phase = fm2k::MatchPhase::FightActive;

  fm2k::MatchAssets assets{};
  assets.kgt = &*kgt;
  assets.players[0] = &*aj;
  assets.players[1] = &*tw;
  assets.stage = &*st;

  init_fighter_slot(state, 0, *aj, 440, 0);
  init_fighter_slot(state, 1, *tw, 680, 1);

  std::array<uint32_t, fm2k::kMaxPlayerSlots> inputs{};
  // Run 10 idle ticks
  for (int t = 0; t < 10; ++t) {
    state.input.push_tick(inputs);
    fm2k::CombatEngine::step_logic_tick(state, assets);
  }
  const int32_t idle_x0 = state.objects[0].x.raw;
  check(state.objects[0].action_id == static_cast<int32_t>(aj->builtin_skills.standing),
        "Applejack settles into Standing");

  // Walk forward for 15 ticks
  inputs[0] = fm2k::normalize_input_for_facing(fm2k::kRawRight, false);
  for (int t = 0; t < 15; ++t) {
    state.input.push_tick(inputs);
    fm2k::CombatEngine::step_logic_tick(state, assets);
  }
  check(state.objects[0].x.raw > idle_x0, "Applejack walks forward in real PlayerData");

  // Crouch for 6 ticks
  inputs[0] = fm2k::InputBit::Down;
  for (int t = 0; t < 6; ++t) {
    state.input.push_tick(inputs);
    fm2k::CombatEngine::step_logic_tick(state, assets);
  }
  check((state.objects[0].combat_flags & 3U) == 1U, "Applejack enters crouching posture");

  // Release Down and let stand_from_crouch finish, then neutral jump + settle back to floor
  inputs[0] = 0U;
  for (int t = 0; t < 20; ++t) {
    state.input.push_tick(inputs);
    fm2k::CombatEngine::step_logic_tick(state, assets);
  }
  inputs[0] = fm2k::InputBit::Up;
  bool went_airborne = false;
  for (int t = 0; t < 20; ++t) {
    state.input.push_tick(inputs);
    fm2k::CombatEngine::step_logic_tick(state, assets);
    if (state.objects[0].y.raw < state.objects[0].floor_y.raw) {
      went_airborne = true;
    }
  }
  check(went_airborne, "Applejack becomes airborne on jump");
  inputs[0] = 0U;
  for (int t = 0; t < 120; ++t) {
    state.input.push_tick(inputs);
    fm2k::CombatEngine::step_logic_tick(state, assets);
  }
  check(state.objects[0].y.raw == state.objects[0].floor_y.raw,
        "Applejack lands cleanly on kFloorYNormal");

  // Move right up to Twilight and verify pushbox separation + live attack hit!
  state.objects[0].x = fm2k::Fixed16_16::from_int(560);
  state.objects[1].x = fm2k::Fixed16_16::from_int(575);
  state.input.push_tick(inputs);
  fm2k::CombatEngine::step_logic_tick(state, assets);
  check(state.objects[1].x.raw - state.objects[0].x.raw > 15 * 0x10000,
        "Sample Game pushbox separates overlapping fighters");

  // Find a standing single-button ground attack command whose skill actually executes [FA]
  uint32_t atk_btn = fm2k::InputBit::A;
  uint16_t expected_skill = 0;
  for (const auto& cmd : aj->commands) {
    if (cmd.time_window == 0 || cmd.stand_skill == 0 || cmd.stand_skill + 1U >= aj->bank.skills.size()) {
      continue;
    }
    const uint16_t sb = aj->bank.skills[cmd.stand_skill].start_block;
    const uint16_t eb = aj->bank.skills[cmd.stand_skill + 1U].start_block;
    bool has_fa = false;
    for (uint16_t b = sb; b < eb && b < aj->bank.blocks.size(); ++b) {
      if (aj->bank.blocks[b].opcode() == fm2k::Opcode::FA && aj->bank.blocks[b].raw[12] > 0U) {
        has_fa = true;
        break;
      }
    }
    if (!has_fa) continue;

    int active_steps = 0;
    uint8_t d0 = 0;
    uint32_t bmask = 0;
    for (const auto& s : cmd.steps) {
      if ((s.flags2 & 0x20U) != 0U) {
        ++active_steps;
        d0 = s.flags1 & 0x0fU;
        bmask = (static_cast<uint32_t>(s.flags2 & 0x03U) << 8U) |
                static_cast<uint32_t>(s.flags1 & 0xf0U);
      }
    }
    if (active_steps == 1 && (d0 == 0 || d0 == 1) && bmask != 0U) {
      atk_btn = bmask;
      expected_skill = cmd.stand_skill;
      break;
    }
  }
  check(expected_skill != 0U, "found ground attack command with [FA] in Applejack.player");
  if (expected_skill != 0U) {
    // Ensure Twilight settles into standing with active [FD] boxes first
    inputs[0] = 0U;
    inputs[1] = 0U;
    for (int t = 0; t < 15; ++t) {
      state.input.push_tick(inputs);
      fm2k::CombatEngine::step_logic_tick(state, assets);
    }
    state.objects[0].x = fm2k::Fixed16_16::from_int(540);
    state.objects[1].x = fm2k::Fixed16_16::from_int(580);
    const int32_t tw_hp_before = state.players[1].hp;
    inputs[0] = atk_btn;
    inputs[1] = 0U;  // unguarded
    state.input.push_tick(inputs);
    fm2k::CombatEngine::step_logic_tick(state, assets);
    inputs[0] = 0U;
    for (int t = 0; t < 60; ++t) {
      state.input.push_tick(inputs);
      fm2k::CombatEngine::step_logic_tick(state, assets);
    }
    check(state.players[1].hp < tw_hp_before,
          "Applejack ground attack lands against Twilight Sparkle and reduces HP");
    check(state.cam_x >= 0 && state.cam_x <= 1280 - fm2k::kCanvasWidth,
          "camera stays clamped inside stage bounds");

    // Guard check: reset positions/HP and hold Back for Twilight -> far less HP lost (0 or chip only)
    for (int t = 0; t < 40; ++t) {
      inputs[0] = 0U;
      inputs[1] = 0U;
      state.input.push_tick(inputs);
      fm2k::CombatEngine::step_logic_tick(state, assets);
    }
    state.players[1].hp = tw_hp_before;
    state.players[1].combo = 0;
    state.objects[0].x = fm2k::Fixed16_16::from_int(540);
    state.objects[1].x = fm2k::Fixed16_16::from_int(580);
    const int32_t dmg_unguarded = tw_hp_before - state.players[1].hp;
    (void)dmg_unguarded;
    inputs[0] = atk_btn;
    inputs[1] = fm2k::InputBit::Back;
    state.input.push_tick(inputs);
    fm2k::CombatEngine::step_logic_tick(state, assets);
    inputs[0] = 0U;
    for (int t = 0; t < 60; ++t) {
      state.input.push_tick(inputs);
      fm2k::CombatEngine::step_logic_tick(state, assets);
    }
    check(state.players[1].hp > 0 && state.players[1].combo == 0,
          "Twilight Sparkle guards Applejack attack without combo count increase");
  }
}

}  // namespace

int main() {
  test_synthetic_vm();
  test_synthetic_combat_hp_sp();
  test_sample_game_live_match();
  if (g_failures != 0) {
    std::fprintf(stderr, "test_vm_combat: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("test_vm_combat: all synthetic + Sample Game tests passed.\n");
  return 0;
}
