#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

#include "fm2k/parity.hpp"
#include "../src/parity/trace_io.hpp"

using namespace fm2k;

namespace {

std::filesystem::path find_repo_root() {
  std::filesystem::path p = std::filesystem::current_path();
  for (int i = 0; i < 6; ++i) {
    if (std::filesystem::exists(p / "tools" / "win_oracle" / "captures")) {
      return p;
    }
    if (p.has_parent_path()) p = p.parent_path();
  }
  return {};
}

void test_serializer_and_diff() {
  SimState state{};
  state.tick_count = 42;
  state.rng.seed = 0x0029e2c0;
  state.speed = GameSpeedParams::from_speed(7);
  state.mode = GameMode::VsSingle;
  state.screen_id = ScreenId::VsMatch;
  state.round_timer_cs = 9899;
  state.round_num = 1;
  state.cam_x = 280;
  state.cam_y = 480;
  state.global_vars[3] = -12;
  state.input.live_masks[0] = 0x12;
  state.input.live_masks[1] = 0x01;
  state.input.head_index = 77;

  state.players[0].main_obj_idx = 0;
  state.players[0].hp = 515;
  state.players[0].max_hp = 515;
  state.players[0].palette_idx = 6;
  state.players[0].slot_vars[0] = 99;
  state.objects[0].type = ObjectType::ScriptActor;
  state.objects[0].x = Fixed16_16{37328312};
  state.objects[0].y = Fixed16_16{60293120};
  state.objects[0].action_id = 1;
  state.objects[0].step = 41;
  state.objects[0].local_vars[2] = 7;

  const auto snap = ParitySerializer::capture(state, 0x12345678u);
  const std::string json = ParitySerializer::to_json(snap);
  ParitySnapshot parsed{};
  assert(parity_io::parse_trace_json_line(json, parsed));

  auto diffs = ParitySerializer::diff(snap, parsed, true);
  assert(diffs.empty());

  parsed.p1.hp = 500;
  parsed.fb_crc32 = 0xdeadbeefu;
  auto diffs2 = ParitySerializer::diff(snap, parsed, true);
  assert(diffs2.size() == 2);
}

void test_real_golden_traces() {
  const auto root = find_repo_root();
  if (root.empty()) {
    std::cout << "Skipping golden capture disk check (captures dir not found from cwd).\n";
    return;
  }

  const auto cm_dir = root / "tools" / "win_oracle" / "captures" / "combat_movement";
  if (!std::filesystem::exists(cm_dir / "match_start.json")) return;

  auto ms = parity_io::load_match_start_json((cm_dir / "match_start.json").string());
  assert(ms.has_value());
  assert(ms->frame == 1560);
  assert(ms->p1_char == "Applejack");
  assert(ms->p2_char == "Twilight_Sparkle");
  assert(ms->stage == "Trixie's_Wagon");
  assert(ms->rng_seed == 0x0029e2c0u);

  const auto km = parity_io::load_key_bindings("");
  auto rec = parity_io::load_rec_file((cm_dir / "combat_movement.rec").string(), km);
  assert(rec.has_value());
  assert(rec->frames.size() == 2100);
  // Frame 1450: P1_RIGHT (VK_0x27) -> kRawRight (0x002)
  assert(rec->at(1450).p1_raw == 0x002u);

  auto trace = parity_io::load_trace_jsonl((cm_dir / "combat_movement.trace.jsonl").string());
  assert(trace.has_value());
  assert(trace->size() == 2100);
  assert((*trace)[1560].rng_seed == 0x0029e2c0u);
  assert((*trace)[1560].p1.hp == 515);
  assert((*trace)[1560].p2.hp == 495);
}

}  // namespace

int main() {
  test_serializer_and_diff();
  test_real_golden_traces();
  std::cout << "test_parity: all tests passed.\n";
  return 0;
}
