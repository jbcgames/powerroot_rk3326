#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "fm2k/combat.hpp"
#include "fm2k/core.hpp"
#include "fm2k/formats.hpp"
#include "fm2k/input.hpp"
#include "fm2k/parity.hpp"
#include "fm2k/types.hpp"
#include "fm2k/vm.hpp"
#ifdef FM2K_HAS_RENDER
#include "fm2k/render.hpp"
#endif

#include "trace_io.hpp"

namespace {

using namespace fm2k;

void print_usage() {
  std::cerr
      << "Usage: fm2k_headless --data <SampleGameDir> --match-start <match_start.json> "
      << "--rec <file.rec> [--trace <golden.trace.jsonl>] "
      << "[--start-frame N] [--max-frames N] [--render-crc] [--halt-on-diff] [--dump-json <out.jsonl>]\n";
}

std::optional<std::string> resolve_char_file(
    const PathResolver& resolver,
    const KgtData& kgt,
    int32_t char_id,
    const std::string& fallback_name) {
  if (char_id >= 0 && static_cast<size_t>(char_id) < kgt.characters.size()) {
    if (auto p = resolver.resolve_asset(kgt.characters[static_cast<size_t>(char_id)], ".player")) {
      return p;
    }
  }
  if (!fallback_name.empty()) {
    return resolver.resolve_asset(fallback_name, ".player");
  }
  return std::nullopt;
}

std::optional<std::string> resolve_stage_file(
    const PathResolver& resolver,
    const KgtData& kgt,
    int32_t stage_id,
    const std::string& fallback_name) {
  if (!fallback_name.empty()) {
    if (auto p = resolver.resolve_asset(fallback_name, ".stage")) {
      return p;
    }
  }
  if (stage_id >= 0 && static_cast<size_t>(stage_id) < kgt.stages.size()) {
    return resolver.resolve_asset(kgt.stages[static_cast<size_t>(stage_id)], ".stage");
  }
  return std::nullopt;
}

void init_fighter_from_snapshot(
    SimState& state,
    int32_t slot_idx,
    int32_t char_id,
    uint32_t palette,
    const PlayerData& pdata,
    const PlayerParitySnapshot& snap) {
  const int32_t obj_idx = ScriptVM::alloc_object(state);
  if (obj_idx < 0) return;

  auto& slot = state.players[static_cast<size_t>(slot_idx)];
  slot = PlayerSlot{};
  slot.loaded = true;
  slot.char_id = char_id;
  slot.main_obj_idx = obj_idx;
  slot.palette_idx = palette;
  slot.hp = snap.hp > 0 ? snap.hp : static_cast<int32_t>(pdata.settings.life_gauge_max);
  slot.max_hp = snap.max_hp > 0 ? snap.max_hp : static_cast<int32_t>(pdata.settings.life_gauge_max);
  slot.red_hp = snap.red_hp;
  slot.damage_trail = snap.red_hp;
  slot.sp_bars = snap.meter_stocks;
  slot.sp_max_bars = static_cast<int32_t>(pdata.settings.special_max_stock);
  slot.sp_sub = snap.meter_fill;
  slot.sp_max_sub = snap.max_meter > 0 ? snap.max_meter : static_cast<int32_t>(pdata.settings.special_gauge_max);
  slot.combo = snap.combo;
  slot.slot_vars = snap.vars;
  slot.team_mask = 0xffU;
  slot.opp_side = (slot_idx == 0) ? 0 : 1;
  slot.nearest_opp_slot = (slot_idx == 0) ? 1 : 0;
  slot.vulnerable = 1;

  auto& obj = state.objects[static_cast<size_t>(obj_idx)];
  obj = Object{};
  obj.type = ObjectType::ScriptActor;
  obj.actor_subtype = ActorSubtype::Fighter;
  obj.owner_slot_idx = slot_idx;
  obj.team_slot_id = static_cast<uint32_t>(slot_idx);
  obj.team_and_flags = 0U;
  obj.priority = 80;
  obj.obj_flags = 0xC0000000u;
  obj.floor_y = Fixed16_16{kFloorYNormal};
  obj.x = Fixed16_16{snap.x};
  obj.y = Fixed16_16{snap.y};
  obj.vx = Fixed16_16{snap.vx};
  obj.vy = Fixed16_16{snap.vy};
  obj.ax = Fixed16_16{snap.ax};
  obj.ay = Fixed16_16{snap.ay};
  obj.facing = static_cast<int32_t>(snap.facing);
  obj.action_id = static_cast<int32_t>(snap.state_id);
  obj.prev_action_id = obj.action_id;
  obj.step = static_cast<int32_t>(snap.frame_idx);
  obj.step_timer = snap.frame_wait;
  obj.hitstop = snap.hitstop;
  obj.combat_flags = snap.combat_flags;
  obj.local_vars = snap.obj_vars;
  obj.img_id = -1;

  // Replay box/reaction setup opcodes [FD]/[FA]/[R] from current skill start up to snap.frame_idx
  // so mid-animation snapshots (like frame 1560) have active push/hurt boxes.
  if (snap.state_id > 0 && snap.state_id < pdata.bank.skills.size()) {
    const uint16_t start_blk = pdata.bank.skills[snap.state_id].start_block;
    const uint32_t end_blk = snap.frame_idx;
    for (uint32_t b = start_blk; b < end_blk && b < pdata.bank.blocks.size(); ++b) {
      const auto& blk = pdata.bank.blocks[b];
      if (blk.opcode() == Opcode::FD) {
        const uint8_t slot_id = blk.raw[9];
        if (slot_id < kMaxBoxesPerObject) {
          const bool empty = (blk.i16(5) == 0 || blk.i16(7) == 0);
          obj.fd_block_indices[slot_id] = empty ? -1 : static_cast<int32_t>(b);
        }
      } else if (blk.opcode() == Opcode::FA) {
        const uint8_t slot_id = blk.raw[9];
        if (slot_id < kMaxBoxesPerObject) {
          const bool empty = (blk.i16(5) == 0 || blk.i16(7) == 0);
          obj.fa_block_indices[slot_id] = empty ? -1 : static_cast<int32_t>(b);
        }
      } else if (blk.opcode() == Opcode::R) {
        obj.reaction_block_index = static_cast<int32_t>(b);
      }
    }
  }
}

void spawn_start_monitor_subobjects(SimState& state, int32_t slot_idx, const PlayerData& pdata) {
  const int32_t parent_idx = state.players[static_cast<size_t>(slot_idx)].main_obj_idx;
  if (parent_idx < 0 || parent_idx >= kMaxObjects) return;
  const uint32_t start_skill = pdata.builtin_skills.start;
  if (start_skill == 0U || start_skill >= pdata.bank.skills.size()) return;
  const uint16_t b_start = pdata.bank.skills[start_skill].start_block;
  const uint16_t b_end = (start_skill + 1U < pdata.bank.skills.size())
                             ? pdata.bank.skills[start_skill + 1U].start_block
                             : static_cast<uint16_t>(pdata.bank.blocks.size());
  for (uint16_t b = b_start; b < b_end && b < pdata.bank.blocks.size(); ++b) {
    const auto& blk = pdata.bank.blocks[b];
    if (blk.opcode() != Opcode::O || (blk.raw[1] & 0x24U) != 0x24U) continue;
    const uint16_t target_skill = blk.u16(2);
    if (target_skill == 0U || target_skill >= pdata.bank.skills.size()) continue;
    const int32_t child_idx = ScriptVM::alloc_object(state);
    if (child_idx < 0) continue;
    const Object& parent = state.objects[static_cast<size_t>(parent_idx)];
    Object& child = state.objects[static_cast<size_t>(child_idx)];
    const int32_t rel_x = static_cast<int32_t>(blk.i16(8)) * 0x10000;
    const int32_t rel_y = static_cast<int32_t>(blk.i16(10)) * 0x10000;
    child.type = ObjectType::ScriptActor;
    child.actor_subtype = ActorSubtype::SubObject;
    child.priority = std::max<int32_t>(10, parent.priority - 1);
    child.x.raw = parent.x.raw + ((parent.facing == 0) ? rel_x : -rel_x);
    child.y.raw = parent.y.raw + rel_y;
    child.floor_y = parent.floor_y;
    child.owner_slot_idx = slot_idx;
    child.team_and_flags = parent.team_and_flags;
    child.facing = parent.facing;
    child.parent_obj_idx = parent_idx;
    child.action_id = static_cast<int32_t>(target_skill);
    child.step = static_cast<int32_t>(pdata.bank.skills[target_skill].start_block) +
                 static_cast<int32_t>(blk.raw[4]);
    child.obj_flags |= 0x60000000U;
    child.parent_offset_x = blk.i16(8);
    child.parent_offset_y = blk.i16(10);
  }
}

}  // namespace

int main(int argc, char** argv) {
  std::string data_dir;
  std::string match_start_path;
  std::string rec_path;
  std::string trace_path;
  std::string dump_json_path;
  int64_t start_frame_override = -1;
  uint64_t max_frames = 0;
  bool render_crc = false;
  bool halt_on_diff = false;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--data" && i + 1 < argc) data_dir = argv[++i];
    else if (arg == "--match-start" && i + 1 < argc) match_start_path = argv[++i];
    else if (arg == "--rec" && i + 1 < argc) rec_path = argv[++i];
    else if (arg == "--trace" && i + 1 < argc) trace_path = argv[++i];
    else if (arg == "--dump-json" && i + 1 < argc) dump_json_path = argv[++i];
    else if (arg == "--start-frame" && i + 1 < argc) start_frame_override = std::strtoll(argv[++i], nullptr, 10);
    else if (arg == "--max-frames" && i + 1 < argc) max_frames = std::strtoull(argv[++i], nullptr, 10);
    else if (arg == "--render-crc") render_crc = true;
    else if (arg == "--halt-on-diff") halt_on_diff = true;
    else {
      print_usage();
      return 2;
    }
  }

  if (data_dir.empty() || match_start_path.empty() || rec_path.empty()) {
    print_usage();
    return 2;
  }

  PathResolver resolver(data_dir);
  auto kgt_path = resolver.resolve("Power Root 3-0.KGT");
  if (!kgt_path) {
    std::cerr << "Failed to locate Power Root 3-0.KGT under " << data_dir << "\n";
    return 1;
  }
  auto kgt = AssetLoader::load_kgt(*kgt_path);
  if (!kgt) {
    std::cerr << "Failed to load " << *kgt_path << "\n";
    return 1;
  }

  std::string game_ini_path;
  if (auto p = resolver.resolve("game.ini")) game_ini_path = *p;
  const auto keymap = parity_io::load_key_bindings(game_ini_path);
  const GameIni game_ini = game_ini_path.empty() ? GameIni{} : AssetLoader::load_game_ini(game_ini_path);

  auto rec = parity_io::load_rec_file(rec_path, keymap);
  if (!rec) {
    std::cerr << "Failed to load .rec: " << rec_path << "\n";
    return 1;
  }

  auto ms = parity_io::load_match_start_json(match_start_path);
  if (!ms) {
    std::cerr << "Failed to load match_start.json: " << match_start_path << "\n";
    return 1;
  }

  std::unordered_map<uint64_t, ParitySnapshot> expected_by_frame;
  uint64_t last_trace_frame = 0;
  if (!trace_path.empty()) {
    auto rows = parity_io::load_trace_jsonl(trace_path);
    if (!rows) {
      std::cerr << "Failed to load golden trace: " << trace_path << "\n";
      return 1;
    }
    for (auto& r : *rows) {
      if (r.frame > last_trace_frame) last_trace_frame = r.frame;
      expected_by_frame.insert_or_assign(r.frame, std::move(r));
    }
    std::cout << "Loaded trace (" << trace_path << "): raw_rows=" << rows->size()
              << " map_rows=" << expected_by_frame.size()
              << " last_frame=" << last_trace_frame << "\n";
  }

  auto p1_path = resolve_char_file(resolver, *kgt, ms->p1_char_id, ms->p1_char);
  auto p2_path = resolve_char_file(resolver, *kgt, ms->p2_char_id, ms->p2_char);
  auto stage_path = resolve_stage_file(resolver, *kgt, ms->stage_id, ms->stage);
  if (!p1_path || !p2_path || !stage_path) {
    std::cerr << "Failed to resolve P1/P2/Stage assets from match_start.json\n";
    return 1;
  }

  auto p1_data = AssetLoader::load_player(*p1_path);
  auto p2_data = AssetLoader::load_player(*p2_path);
  auto stage_data = AssetLoader::load_stage(*stage_path);
  if (!p1_data || !p2_data || !stage_data) {
    std::cerr << "Failed to parse P1/P2/Stage assets\n";
    return 1;
  }

  const uint64_t start_frame =
      (start_frame_override >= 0) ? static_cast<uint64_t>(start_frame_override) : ms->frame;

  SimState state{};
  state.tick_count = start_frame;
  state.speed = GameSpeedParams::from_speed(ms->game_speed > 0 ? ms->game_speed : game_ini.game_speed);
  state.mode = static_cast<GameMode>(ms->vs_mode);
  state.screen_id = static_cast<ScreenId>(ms->match_state);
  state.match_phase = static_cast<MatchPhase>(ms->match_phase);
  state.round_num = ms->round_num;
  state.round_timer_cs = ms->round_timer_cs;
  state.cam_x = ms->cam_x;
  state.cam_y = ms->cam_y;
  state.rng.seed = ms->rng_seed;

  PlayerParitySnapshot p1_init{};
  p1_init.hp = ms->p1_hp;
  p1_init.x = ms->p1_x;
  p1_init.y = ms->p1_y;
  p1_init.facing = ms->p1_facing;
  p1_init.state_id = ms->p1_state_id;
  p1_init.palette = ms->p1_palette;

  PlayerParitySnapshot p2_init{};
  p2_init.hp = ms->p2_hp;
  p2_init.x = ms->p2_x;
  p2_init.y = ms->p2_y;
  p2_init.facing = ms->p2_facing;
  p2_init.state_id = ms->p2_state_id;
  p2_init.palette = ms->p2_palette;

  if (auto it = expected_by_frame.find(start_frame); it != expected_by_frame.end()) {
    const auto& row = it->second;
    state.rng.seed = row.rng_seed;
    state.input.head_index = row.input_ring_idx;
    state.global_vars = row.global_vars;
    state.cam_x = row.cam_x;
    state.cam_y = row.cam_y;
    state.round_timer_cs = row.round_timer_cs;
    state.round_num = row.round_num;
    p1_init = row.p1;
    p2_init = row.p2;
  }

  init_fighter_from_snapshot(state, 0, ms->p1_char_id, ms->p1_palette, *p1_data, p1_init);
  init_fighter_from_snapshot(state, 1, ms->p2_char_id, ms->p2_palette, *p2_data, p2_init);
  spawn_start_monitor_subobjects(state, 0, *p1_data);
  spawn_start_monitor_subobjects(state, 1, *p2_data);
  ScriptVM::rebuild_render_order(state);

  // Pre-populate the 1024-tick InputRingBuffer with prior .rec frames up to start_frame
  // so [COM] special/dash motions spanning start_frame have accurate history.
  {
    const uint64_t hist_begin = (start_frame > 120) ? (start_frame - 120) : 0;
    const uint32_t saved_head = state.input.head_index;
    const uint32_t ring_len = static_cast<uint32_t>(start_frame - hist_begin + 1);
    const bool p1_left0 = (p1_init.facing != 0);
    const bool p2_left0 = (p2_init.facing != 0);
    state.input.head_index = (saved_head + kInputRingSize - (ring_len % kInputRingSize)) % kInputRingSize;
    for (uint64_t hf = hist_begin; hf <= start_frame; ++hf) {
      const auto hraw = rec->at(hf);
      std::array<uint32_t, kMaxPlayerSlots> hmasks{};
      hmasks[0] = normalize_input_for_facing(hraw.p1_raw, p1_left0);
      hmasks[1] = normalize_input_for_facing(hraw.p2_raw, p2_left0);
      state.input.push_tick(hmasks);
    }
    state.input.head_index = saved_head;
  }

  MatchAssets assets{};
  assets.kgt = &*kgt;
  assets.players[0] = &*p1_data;
  assets.players[1] = &*p2_data;
  assets.stage = &*stage_data;

  std::ofstream dump_out;
  if (!dump_json_path.empty()) {
    dump_out.open(dump_json_path, std::ios::out | std::ios::trunc);
  }

#ifdef FM2K_HAS_RENDER
  SoftwareRenderer555 renderer;
  SpriteCache sprite_cache;
  Framebuffer555 fb;
#endif

  uint64_t end_frame = last_trace_frame;
  if (end_frame == 0 && !rec->frames.empty()) {
    end_frame = rec->frames.size() - 1;
  }
  if (max_frames > 0 && start_frame + max_frames < end_frame) {
    end_frame = start_frame + max_frames;
  }

  uint64_t total_checked = 0;
  uint64_t exact_matches = 0;
  bool reported_first_diff = false;

  for (uint64_t f = start_frame + 1; f <= end_frame; ++f) {
    const auto raw = rec->at(f);
    std::array<uint32_t, kMaxPlayerSlots> slot_masks{};
    const int32_t p1_obj = state.players[0].main_obj_idx;
    const int32_t p2_obj = state.players[1].main_obj_idx;
    const bool p1_left = (p1_obj >= 0) && (state.objects[static_cast<size_t>(p1_obj)].facing != 0);
    const bool p2_left = (p2_obj >= 0) && (state.objects[static_cast<size_t>(p2_obj)].facing != 0);
    slot_masks[0] = normalize_input_for_facing(raw.p1_raw, p1_left);
    slot_masks[1] = normalize_input_for_facing(raw.p2_raw, p2_left);
    state.input.push_tick(slot_masks);

    state.tick_count = f - 1;
    CombatEngine::step_logic_tick(state, assets);
    state.tick_count = f;

    uint32_t fb_crc = 0;
#ifdef FM2K_HAS_RENDER
    if (render_crc) {
      renderer.render_frame(state, assets, sprite_cache, fb);
      fb_crc = fb.crc32();
    }
#else
    (void)render_crc;
#endif

    const auto snap = ParitySerializer::capture(state, fb_crc);
    if (dump_out.is_open()) {
      dump_out << ParitySerializer::to_json(snap) << "\n";
    }

    if (auto it = expected_by_frame.find(f); it != expected_by_frame.end()) {
      ++total_checked;
      auto diffs = ParitySerializer::diff(it->second, snap, render_crc);
      if (diffs.empty()) {
        ++exact_matches;
      } else if (!reported_first_diff) {
        reported_first_diff = true;
        std::cout << "FIRST DIVERGENCE at frame " << f << " (" << diffs.size() << " fields):\n";
        for (size_t d = 0; d < diffs.size() && d < 16; ++d) {
          std::cout << "  " << diffs[d].field << ": expected=" << diffs[d].expected
                    << " actual=" << diffs[d].actual << "\n";
        }
        if (halt_on_diff) break;
      }
    }
  }

  std::cout << "fm2k_headless summary: start=" << start_frame << " end=" << end_frame
            << " checked=" << total_checked << " exact_matches=" << exact_matches << "\n";
  if (total_checked > 0 && exact_matches == total_checked) {
    std::cout << "PARITY PASS: 100% 1:1 match across all " << total_checked << " frames!\n";
    return 0;
  }
  return (total_checked > 0 && exact_matches != total_checked) ? 1 : 0;
}
