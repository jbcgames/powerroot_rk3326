#include "trace_io.hpp"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace fm2k::parity_io {
namespace {

std::string_view trim_sv(std::string_view sv) {
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
  return sv;
}

std::string trim(std::string_view sv) {
  return std::string(trim_sv(sv));
}

bool read_file_str(const std::string& path, std::string& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  out = ss.str();
  return true;
}

// Minimal, fast JSON key lookup helpers for flat/nested win_oracle JSON objects.
bool find_json_value_start(std::string_view json, std::string_view key, size_t& out_pos) {
  std::string pat = "\"";
  pat += key;
  pat += "\"";
  size_t pos = 0;
  while ((pos = json.find(pat, pos)) != std::string_view::npos) {
    size_t after = pos + pat.size();
    while (after < json.size() && std::isspace(static_cast<unsigned char>(json[after]))) ++after;
    if (after < json.size() && json[after] == ':') {
      ++after;
      while (after < json.size() && std::isspace(static_cast<unsigned char>(json[after]))) ++after;
      out_pos = after;
      return true;
    }
    pos = after;
  }
  return false;
}

bool json_get_i64(std::string_view json, std::string_view key, int64_t& out) {
  size_t pos = 0;
  if (!find_json_value_start(json, key, pos)) return false;
  if (pos >= json.size() || json.substr(pos, 4) == "null") return false;
  const char* start = json.data() + pos;
  char* end = nullptr;
  long long v = std::strtoll(start, &end, 10);
  if (end == start) return false;
  out = static_cast<int64_t>(v);
  return true;
}

bool json_get_u64(std::string_view json, std::string_view key, uint64_t& out) {
  size_t pos = 0;
  if (!find_json_value_start(json, key, pos)) return false;
  if (pos >= json.size() || json.substr(pos, 4) == "null") return false;
  if (json[pos] == '"') {
    ++pos;
    const char* start = json.data() + pos;
    char* end = nullptr;
    unsigned long long v = std::strtoull(start, &end, 0);
    if (end == start) return false;
    out = static_cast<uint64_t>(v);
    return true;
  }
  const char* start = json.data() + pos;
  char* end = nullptr;
  unsigned long long v = std::strtoull(start, &end, 0);
  if (end == start) return false;
  out = static_cast<uint64_t>(v);
  return true;
}

bool json_get_str(std::string_view json, std::string_view key, std::string& out) {
  size_t pos = 0;
  if (!find_json_value_start(json, key, pos)) return false;
  if (pos >= json.size() || json[pos] != '"') return false;
  ++pos;
  std::string res;
  while (pos < json.size()) {
    char c = json[pos++];
    if (c == '"') {
      out = std::move(res);
      return true;
    }
    if (c == '\\' && pos < json.size()) {
      char esc = json[pos++];
      if (esc == '"' || esc == '\\' || esc == '/') res.push_back(esc);
      else if (esc == 'n') res.push_back('\n');
      else if (esc == 't') res.push_back('\t');
      else res.push_back(esc);
    } else {
      res.push_back(c);
    }
  }
  return false;
}

template <size_t N>
bool json_get_i16_array(std::string_view json, std::string_view key, std::array<int16_t, N>& out) {
  size_t pos = 0;
  if (!find_json_value_start(json, key, pos)) return false;
  if (pos >= json.size() || json[pos] != '[') return false;
  ++pos;
  for (size_t i = 0; i < N; ++i) {
    while (pos < json.size() && (std::isspace(static_cast<unsigned char>(json[pos])) || json[pos] == ',')) ++pos;
    if (pos >= json.size() || json[pos] == ']') break;
    const char* start = json.data() + pos;
    char* end = nullptr;
    long v = std::strtol(start, &end, 10);
    if (end == start) return false;
    out[i] = static_cast<int16_t>(v);
    pos = static_cast<size_t>(end - json.data());
  }
  return true;
}

void parse_player_watch(std::string_view wjson, const std::string& pfx, PlayerParitySnapshot& p) {
  int64_t iv = 0;
  uint64_t uv = 0;
  if (json_get_i64(wjson, pfx + "_hp", iv)) p.hp = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, pfx + "_max_hp", iv)) p.max_hp = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, pfx + "_red_hp", iv)) p.red_hp = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, pfx + "_meter_stocks", iv)) p.meter_stocks = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, pfx + "_meter_fill", iv)) p.meter_fill = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, pfx + "_max_meter", iv)) p.max_meter = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, pfx + "_combo", iv)) p.combo = static_cast<int32_t>(iv);
  if (json_get_u64(wjson, pfx + "_palette", uv)) p.palette = static_cast<uint32_t>(uv);
  json_get_i16_array(wjson, pfx + "_vars", p.vars);

  if (json_get_u64(wjson, pfx + "_status", uv)) p.status = static_cast<uint32_t>(uv);
  if (json_get_i64(wjson, pfx + "_x", iv)) p.x = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, pfx + "_y", iv)) p.y = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, pfx + "_vx", iv)) p.vx = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, pfx + "_vy", iv)) p.vy = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, pfx + "_ax", iv)) p.ax = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, pfx + "_ay", iv)) p.ay = static_cast<int32_t>(iv);
  if (json_get_u64(wjson, pfx + "_frame_idx", uv)) p.frame_idx = static_cast<uint32_t>(uv);
  if (json_get_u64(wjson, pfx + "_state_id", uv)) p.state_id = static_cast<uint32_t>(uv);
  if (json_get_i64(wjson, pfx + "_frame_wait", iv)) p.frame_wait = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, pfx + "_hitstop", iv)) p.hitstop = static_cast<int32_t>(iv);
  if (json_get_u64(wjson, pfx + "_facing", uv)) p.facing = static_cast<uint32_t>(uv);
  json_get_i16_array(wjson, pfx + "_obj_vars", p.obj_vars);
  if (json_get_u64(wjson, pfx + "_combat_flags", uv)) p.combat_flags = static_cast<uint32_t>(uv);
}

uint32_t symbolic_bit_index(std::string_view tok, int& out_player) {
  out_player = 0;
  if (tok.rfind("P1_", 0) == 0) {
    out_player = 1;
    tok.remove_prefix(3);
  } else if (tok.rfind("P2_", 0) == 0) {
    out_player = 2;
    tok.remove_prefix(3);
  } else {
    return 0;
  }
  if (tok == "LEFT") return 0x001;
  if (tok == "RIGHT") return 0x002;
  if (tok == "UP") return 0x004;
  if (tok == "DOWN") return 0x008;
  if (tok == "A") return 0x010;
  if (tok == "B") return 0x020;
  if (tok == "C") return 0x040;
  if (tok == "D") return 0x080;
  if (tok == "E") return 0x100;
  if (tok == "F") return 0x200;
  if (tok == "PAUSE") return 0x400;
  return 0;
}

}  // namespace

KeyBindingMap load_key_bindings(const std::string& game_ini_path) {
  KeyBindingMap km{};
  std::string raw;
  if (!read_file_str(game_ini_path, raw)) return km;

  // Map CP932 suffixes (converted to UTF-8 via cp932_to_utf8) to bit index 0..10:
  // 0=Left(右 in INI), 1=Right(左 in INI), 2=Up(上), 3=Down(下), 4..9=A..F(Ａ..Ｆ), 10=PAUSE
  std::string utf8 = cp932_to_utf8(raw);
  std::istringstream iss(utf8);
  std::string line;
  while (std::getline(iss, line)) {
    line = trim(line);
    if (line.empty() || line[0] == '[') continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string k = trim(line.substr(0, eq));
    int val = std::atoi(trim(line.substr(eq + 1)).c_str());
    if (val <= 0 || val >= 256) continue;

    auto assign_if = [&](int player, const char* suffix, size_t idx) {
      std::string full = std::string("Player") + (player == 1 ? "1" : "2") + " KEY " + suffix;
      if (k == full) {
        if (player == 1) km.p1_vks[idx] = static_cast<uint8_t>(val);
        else km.p2_vks[idx] = static_cast<uint8_t>(val);
      }
    };
    for (int p : {1, 2}) {
      assign_if(p, "\xe5\x8f\xb3", 0);  // 右 -> Left in Sample Game/game.ini
      assign_if(p, "\xe5\xb7\xa6", 1);  // 左 -> Right in Sample Game/game.ini
      assign_if(p, "\xe4\xb8\x8a", 2);  // 上 -> Up
      assign_if(p, "\xe4\xb8\x8b", 3);  // 下 -> Down
      assign_if(p, "\xef\xbc\xa1", 4);  // Ａ
      assign_if(p, "\xef\xbc\xa2", 5);  // Ｂ
      assign_if(p, "\xef\xbc\xa3", 6);  // Ｃ
      assign_if(p, "\xef\xbc\xa4", 7);  // Ｄ
      assign_if(p, "\xef\xbc\xa5", 8);  // Ｅ
      assign_if(p, "\xef\xbc\xa6", 9);  // Ｆ
      assign_if(p, "PAUSE", 10);
    }
  }
  return km;
}

std::optional<RecSchedule> load_rec_file(const std::string& rec_path, const KeyBindingMap& keys) {
  std::string content;
  if (!read_file_str(rec_path, content)) return std::nullopt;

  RecSchedule sched;
  std::istringstream iss(content);
  std::string line;
  while (std::getline(iss, line)) {
    std::string t = trim(line);
    if (t.empty() || t[0] == '#') continue;
    size_t hash_pos = t.find('#');
    if (hash_pos != std::string::npos) {
      t = trim(t.substr(0, hash_pos));
    }
    if (t.empty()) continue;

    std::istringstream lss(t);
    std::string frame_tok;
    if (!(lss >> frame_tok)) continue;

    uint32_t f_start = 0;
    uint32_t f_end = 0;
    size_t dash = frame_tok.find('-');
    if (dash == std::string::npos) {
      f_start = f_end = static_cast<uint32_t>(std::strtoul(frame_tok.c_str(), nullptr, 10));
    } else {
      f_start = static_cast<uint32_t>(std::strtoul(frame_tok.substr(0, dash).c_str(), nullptr, 10));
      f_end = static_cast<uint32_t>(std::strtoul(frame_tok.substr(dash + 1).c_str(), nullptr, 10));
    }

    RecFrameRaw raw{};
    std::string tok;
    while (lss >> tok) {
      if (tok == "NONE" || tok == "-") continue;
      if (tok.rfind("VK_", 0) == 0 || tok.rfind("0x", 0) == 0 || tok.rfind("0X", 0) == 0) {
        const char* num = (tok.rfind("VK_", 0) == 0) ? (tok.c_str() + 3) : tok.c_str();
        uint32_t vk = static_cast<uint32_t>(std::strtoul(num, nullptr, 0));
        for (size_t bit = 0; bit < 11; ++bit) {
          if (keys.p1_vks[bit] == vk) raw.p1_raw |= (1u << bit);
          if (keys.p2_vks[bit] == vk) raw.p2_raw |= (1u << bit);
        }
      } else {
        int player = 0;
        uint32_t mask = symbolic_bit_index(tok, player);
        if (player == 1) raw.p1_raw |= mask;
        else if (player == 2) raw.p2_raw |= mask;
      }
    }

    if (f_end >= sched.frames.size()) {
      sched.frames.resize(static_cast<size_t>(f_end) + 1);
    }
    for (uint32_t f = f_start; f <= f_end; ++f) {
      sched.frames[f] = raw;
    }
  }
  return sched;
}

std::optional<MatchStartMetadata> load_match_start_json(const std::string& path) {
  std::string content;
  if (!read_file_str(path, content)) return std::nullopt;

  MatchStartMetadata m{};
  int64_t iv = 0;
  uint64_t uv = 0;
  if (json_get_u64(content, "frame", uv)) m.frame = uv;
  if (json_get_u64(content, "match_enter_frame", uv)) m.match_enter_frame = uv;
  if (json_get_u64(content, "rng_seed", uv)) m.rng_seed = static_cast<uint32_t>(uv);
  if (json_get_i64(content, "game_speed", iv)) m.game_speed = static_cast<int32_t>(iv);
  if (json_get_i64(content, "vs_mode", iv)) m.vs_mode = static_cast<int32_t>(iv);
  if (json_get_i64(content, "match_state", iv)) m.match_state = static_cast<int32_t>(iv);
  if (json_get_i64(content, "match_phase", iv)) m.match_phase = static_cast<int32_t>(iv);
  if (json_get_i64(content, "round_num", iv)) m.round_num = static_cast<int32_t>(iv);
  if (json_get_i64(content, "round_timer_cs", iv)) m.round_timer_cs = static_cast<int32_t>(iv);

  json_get_str(content, "p1_char", m.p1_char);
  if (json_get_i64(content, "p1_char_id", iv)) m.p1_char_id = static_cast<int32_t>(iv);
  if (json_get_u64(content, "p1_palette", uv)) m.p1_palette = static_cast<uint32_t>(uv);
  if (json_get_i64(content, "p1_hp", iv)) m.p1_hp = static_cast<int32_t>(iv);
  if (json_get_i64(content, "p1_x", iv)) m.p1_x = static_cast<int32_t>(iv);
  if (json_get_i64(content, "p1_y", iv)) m.p1_y = static_cast<int32_t>(iv);
  if (json_get_u64(content, "p1_facing", uv)) m.p1_facing = static_cast<uint32_t>(uv);
  if (json_get_u64(content, "p1_state_id", uv)) m.p1_state_id = static_cast<uint32_t>(uv);

  json_get_str(content, "p2_char", m.p2_char);
  if (json_get_i64(content, "p2_char_id", iv)) m.p2_char_id = static_cast<int32_t>(iv);
  if (json_get_u64(content, "p2_palette", uv)) m.p2_palette = static_cast<uint32_t>(uv);
  if (json_get_i64(content, "p2_hp", iv)) m.p2_hp = static_cast<int32_t>(iv);
  if (json_get_i64(content, "p2_x", iv)) m.p2_x = static_cast<int32_t>(iv);
  if (json_get_i64(content, "p2_y", iv)) m.p2_y = static_cast<int32_t>(iv);
  if (json_get_u64(content, "p2_facing", uv)) m.p2_facing = static_cast<uint32_t>(uv);
  if (json_get_u64(content, "p2_state_id", uv)) m.p2_state_id = static_cast<uint32_t>(uv);

  json_get_str(content, "stage", m.stage);
  if (json_get_i64(content, "stage_id", iv)) m.stage_id = static_cast<int32_t>(iv);
  if (json_get_i64(content, "cam_x", iv)) m.cam_x = static_cast<int32_t>(iv);
  if (json_get_i64(content, "cam_y", iv)) m.cam_y = static_cast<int32_t>(iv);
  return m;
}

bool parse_trace_json_line(std::string_view line, ParitySnapshot& out_snap) {
  line = trim_sv(line);
  if (line.empty()) return false;

  uint64_t uv = 0;
  int64_t iv = 0;
  if (!json_get_u64(line, "frame", uv)) return false;
  out_snap = ParitySnapshot{};
  out_snap.frame = uv;
  if (json_get_u64(line, "fb_crc32", uv)) out_snap.fb_crc32 = static_cast<uint32_t>(uv);
  if (json_get_u64(line, "p1_in", uv)) out_snap.p1_in = static_cast<uint32_t>(uv);
  if (json_get_u64(line, "p2_in", uv)) out_snap.p2_in = static_cast<uint32_t>(uv);

  size_t wpos = 0;
  std::string_view wjson = line;
  if (find_json_value_start(line, "watch", wpos)) {
    wjson = line.substr(wpos);
  }
  if (json_get_u64(wjson, "rng_seed", uv)) out_snap.rng_seed = static_cast<uint32_t>(uv);
  if (json_get_i64(wjson, "game_speed", iv)) out_snap.game_speed = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, "speed_pct", iv)) out_snap.speed_pct = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, "vs_mode", iv)) out_snap.vs_mode = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, "match_state", iv)) out_snap.match_state = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, "round_timer_cs", iv)) out_snap.round_timer_cs = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, "round_num", iv)) out_snap.round_num = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, "cam_x", iv)) out_snap.cam_x = static_cast<int32_t>(iv);
  if (json_get_i64(wjson, "cam_y", iv)) out_snap.cam_y = static_cast<int32_t>(iv);
  if (json_get_u64(wjson, "p1_in", uv)) out_snap.p1_in = static_cast<uint32_t>(uv);
  if (json_get_u64(wjson, "p2_in", uv)) out_snap.p2_in = static_cast<uint32_t>(uv);
  if (json_get_u64(wjson, "input_ring_idx", uv)) out_snap.input_ring_idx = static_cast<uint32_t>(uv);
  json_get_i16_array(wjson, "global_vars", out_snap.global_vars);

  parse_player_watch(wjson, "p1", out_snap.p1);
  parse_player_watch(wjson, "p2", out_snap.p2);
  return true;
}

std::optional<std::vector<ParitySnapshot>> load_trace_jsonl(const std::string& path) {
  std::string content;
  if (!read_file_str(path, content)) return std::nullopt;
  std::vector<ParitySnapshot> rows;
  std::istringstream in(content);
  std::string line;
  while (std::getline(in, line)) {
    ParitySnapshot snap{};
    if (parse_trace_json_line(line, snap)) {
      rows.push_back(std::move(snap));
    }
  }
  return rows;
}

}  // namespace fm2k::parity_io
