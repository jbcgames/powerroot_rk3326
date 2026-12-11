#include "fm2k/parity.hpp"

#include <cstdio>
#include <sstream>
#include <string>

namespace fm2k {
namespace {

PlayerParitySnapshot capture_player(const SimState& state, int32_t slot_idx) {
  PlayerParitySnapshot out{};
  const auto& slot = state.players[static_cast<size_t>(slot_idx)];
  out.hp = slot.hp;
  out.max_hp = slot.max_hp;
  out.red_hp = slot.damage_trail;
  out.meter_stocks = slot.sp_bars;
  out.meter_fill = slot.sp_sub;
  out.max_meter = slot.sp_max_sub;
  out.combo = slot.combo;
  out.palette = slot.palette_idx;
  out.vars = slot.slot_vars;

  if (slot.main_obj_idx >= 0 && slot.main_obj_idx < kMaxObjects) {
    const auto& obj = state.objects[static_cast<size_t>(slot.main_obj_idx)];
    out.status = static_cast<uint32_t>(obj.type);
    out.x = obj.x.raw;
    out.y = obj.y.raw;
    out.vx = obj.vx.raw;
    out.vy = obj.vy.raw;
    out.ax = obj.ax.raw;
    out.ay = obj.ay.raw;
    out.frame_idx = static_cast<uint32_t>(obj.step);
    out.state_id = static_cast<uint32_t>(obj.action_id);
    out.frame_wait = obj.step_timer;
    out.hitstop = obj.hitstop;
    out.facing = static_cast<uint32_t>(obj.facing);
    out.obj_vars = obj.local_vars;
    out.combat_flags = obj.combat_flags;
  }
  return out;
}

template <size_t N>
void append_i16_array(std::ostringstream& os, const std::array<int16_t, N>& arr) {
  os << '[';
  for (size_t i = 0; i < N; ++i) {
    if (i > 0) os << ',';
    os << arr[i];
  }
  os << ']';
}

void append_player_json(std::ostringstream& os, const char* prefix, const PlayerParitySnapshot& p) {
  os << ",\"" << prefix << "_hp\":" << p.hp
     << ",\"" << prefix << "_max_hp\":" << p.max_hp
     << ",\"" << prefix << "_red_hp\":" << p.red_hp
     << ",\"" << prefix << "_meter_stocks\":" << p.meter_stocks
     << ",\"" << prefix << "_meter_fill\":" << p.meter_fill
     << ",\"" << prefix << "_max_meter\":" << p.max_meter
     << ",\"" << prefix << "_combo\":" << p.combo
     << ",\"" << prefix << "_palette\":" << p.palette
     << ",\"" << prefix << "_vars\":";
  append_i16_array(os, p.vars);
  os << ",\"" << prefix << "_status\":" << p.status
     << ",\"" << prefix << "_x\":" << p.x
     << ",\"" << prefix << "_y\":" << p.y
     << ",\"" << prefix << "_vx\":" << p.vx
     << ",\"" << prefix << "_vy\":" << p.vy
     << ",\"" << prefix << "_ax\":" << p.ax
     << ",\"" << prefix << "_ay\":" << p.ay
     << ",\"" << prefix << "_frame_idx\":" << p.frame_idx
     << ",\"" << prefix << "_state_id\":" << p.state_id
     << ",\"" << prefix << "_frame_wait\":" << p.frame_wait
     << ",\"" << prefix << "_hitstop\":" << p.hitstop
     << ",\"" << prefix << "_facing\":" << p.facing
     << ",\"" << prefix << "_obj_vars\":";
  append_i16_array(os, p.obj_vars);
  os << ",\"" << prefix << "_combat_flags\":" << p.combat_flags;
}

template <typename T>
void check_eq(
    std::vector<ParityDiffField>& diffs,
    const std::string& name,
    const T& exp,
    const T& act) {
  if (exp != act) {
    diffs.push_back(ParityDiffField{name, std::to_string(exp), std::to_string(act)});
  }
}

void check_player_eq(
    std::vector<ParityDiffField>& diffs,
    const std::string& prefix,
    const PlayerParitySnapshot& e,
    const PlayerParitySnapshot& a) {
  check_eq(diffs, prefix + ".hp", e.hp, a.hp);
  check_eq(diffs, prefix + ".max_hp", e.max_hp, a.max_hp);
  check_eq(diffs, prefix + ".red_hp", e.red_hp, a.red_hp);
  check_eq(diffs, prefix + ".meter_stocks", e.meter_stocks, a.meter_stocks);
  check_eq(diffs, prefix + ".meter_fill", e.meter_fill, a.meter_fill);
  check_eq(diffs, prefix + ".max_meter", e.max_meter, a.max_meter);
  check_eq(diffs, prefix + ".combo", e.combo, a.combo);
  check_eq(diffs, prefix + ".palette", e.palette, a.palette);
  for (size_t i = 0; i < kNumVars; ++i) {
    check_eq(diffs, prefix + ".vars[" + std::to_string(i) + "]", e.vars[i], a.vars[i]);
  }
  check_eq(diffs, prefix + ".status", e.status, a.status);
  check_eq(diffs, prefix + ".x", e.x, a.x);
  check_eq(diffs, prefix + ".y", e.y, a.y);
  check_eq(diffs, prefix + ".vx", e.vx, a.vx);
  check_eq(diffs, prefix + ".vy", e.vy, a.vy);
  check_eq(diffs, prefix + ".ax", e.ax, a.ax);
  check_eq(diffs, prefix + ".ay", e.ay, a.ay);
  check_eq(diffs, prefix + ".frame_idx", e.frame_idx, a.frame_idx);
  check_eq(diffs, prefix + ".state_id", e.state_id, a.state_id);
  check_eq(diffs, prefix + ".frame_wait", e.frame_wait, a.frame_wait);
  check_eq(diffs, prefix + ".hitstop", e.hitstop, a.hitstop);
  check_eq(diffs, prefix + ".facing", e.facing, a.facing);
  for (size_t i = 0; i < kNumVars; ++i) {
    check_eq(diffs, prefix + ".obj_vars[" + std::to_string(i) + "]", e.obj_vars[i], a.obj_vars[i]);
  }
  check_eq(diffs, prefix + ".combat_flags", e.combat_flags, a.combat_flags);
}

}  // namespace

ParitySnapshot ParitySerializer::capture(const SimState& state, uint32_t fb_crc32) {
  ParitySnapshot snap{};
  snap.frame = state.tick_count;
  snap.rng_seed = state.rng.seed;
  snap.game_speed = state.speed.game_speed;
  snap.speed_pct = state.speed.speed_pct;
  snap.vs_mode = static_cast<int32_t>(state.mode);
  snap.match_state = static_cast<int32_t>(state.screen_id);
  snap.round_timer_cs = state.round_timer_cs;
  snap.round_num = state.round_num;
  snap.cam_x = state.cam_x;
  snap.cam_y = state.cam_y;
  snap.p1_in = state.input.live_masks[0];
  snap.p2_in = state.input.live_masks[1];
  snap.input_ring_idx = state.input.head_index;
  snap.global_vars = state.global_vars;
  snap.p1 = capture_player(state, 0);
  snap.p2 = capture_player(state, 1);
  snap.fb_crc32 = fb_crc32;
  return snap;
}

std::string ParitySerializer::to_json(const ParitySnapshot& snap) {
  char crc_buf[16];
  std::snprintf(crc_buf, sizeof(crc_buf), "0x%x", snap.fb_crc32);

  std::ostringstream os;
  os << "{\"frame\":" << snap.frame
     << ",\"fb_crc32\":\"" << crc_buf << "\""
     << ",\"p1_in\":" << snap.p1_in
     << ",\"p2_in\":" << snap.p2_in
     << ",\"watch\":{"
     << "\"rng_seed\":" << snap.rng_seed
     << ",\"game_speed\":" << snap.game_speed
     << ",\"speed_pct\":" << snap.speed_pct
     << ",\"vs_mode\":" << snap.vs_mode
     << ",\"match_state\":" << snap.match_state
     << ",\"round_timer_cs\":" << snap.round_timer_cs
     << ",\"round_num\":" << snap.round_num
     << ",\"cam_x\":" << snap.cam_x
     << ",\"cam_y\":" << snap.cam_y
     << ",\"p1_in\":" << snap.p1_in
     << ",\"p2_in\":" << snap.p2_in
     << ",\"input_ring_idx\":" << snap.input_ring_idx
     << ",\"global_vars\":";
  append_i16_array(os, snap.global_vars);
  append_player_json(os, "p1", snap.p1);
  append_player_json(os, "p2", snap.p2);
  os << "}}";
  return os.str();
}

std::vector<ParityDiffField> ParitySerializer::diff(
    const ParitySnapshot& expected,
    const ParitySnapshot& actual,
    bool check_fb_crc32) {
  std::vector<ParityDiffField> diffs;
  check_eq(diffs, "rng_seed", expected.rng_seed, actual.rng_seed);
  check_eq(diffs, "game_speed", expected.game_speed, actual.game_speed);
  check_eq(diffs, "speed_pct", expected.speed_pct, actual.speed_pct);
  check_eq(diffs, "vs_mode", expected.vs_mode, actual.vs_mode);
  check_eq(diffs, "match_state", expected.match_state, actual.match_state);
  check_eq(diffs, "round_timer_cs", expected.round_timer_cs, actual.round_timer_cs);
  check_eq(diffs, "round_num", expected.round_num, actual.round_num);
  check_eq(diffs, "cam_x", expected.cam_x, actual.cam_x);
  check_eq(diffs, "cam_y", expected.cam_y, actual.cam_y);
  check_eq(diffs, "p1_in", expected.p1_in, actual.p1_in);
  check_eq(diffs, "p2_in", expected.p2_in, actual.p2_in);
  check_eq(diffs, "input_ring_idx", expected.input_ring_idx, actual.input_ring_idx);
  for (size_t i = 0; i < kNumVars; ++i) {
    check_eq(diffs, "global_vars[" + std::to_string(i) + "]", expected.global_vars[i], actual.global_vars[i]);
  }
  check_player_eq(diffs, "p1", expected.p1, actual.p1);
  check_player_eq(diffs, "p2", expected.p2, actual.p2);

  if (check_fb_crc32 && expected.fb_crc32 != actual.fb_crc32) {
    char exp_buf[16], act_buf[16];
    std::snprintf(exp_buf, sizeof(exp_buf), "0x%x", expected.fb_crc32);
    std::snprintf(act_buf, sizeof(act_buf), "0x%x", actual.fb_crc32);
    diffs.push_back(ParityDiffField{"fb_crc32", exp_buf, act_buf});
  }
  return diffs;
}

}  // namespace fm2k
