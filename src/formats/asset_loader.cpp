#include "fm2k/formats.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <string_view>

#include "fm2k/core.hpp"

namespace fm2k {

namespace {

class FileStreamReader {
 public:
  explicit FileStreamReader(const std::string& path) : in_(path, std::ios::binary | std::ios::ate) {
    if (!in_) {
      ok_ = false;
      return;
    }
    const auto end_pos = in_.tellg();
    if (end_pos < 0) {
      ok_ = false;
      return;
    }
    file_size_ = static_cast<uint64_t>(end_pos);
    in_.seekg(0, std::ios::beg);
  }

  bool ok() const { return ok_; }
  uint64_t size() const { return file_size_; }
  uint64_t tell() const { return pos_; }
  uint64_t remaining() const { return ok_ && pos_ <= file_size_ ? (file_size_ - pos_) : 0; }

  bool read_into(void* dst, size_t n) {
    if (!ok_ || n > remaining()) {
      ok_ = false;
      return false;
    }
    if (n == 0) return true;
    if (!in_.read(static_cast<char*>(dst), static_cast<std::streamsize>(n))) {
      ok_ = false;
      return false;
    }
    pos_ += n;
    return true;
  }

  bool skip(uint64_t n) {
    if (!ok_ || n > remaining()) {
      ok_ = false;
      return false;
    }
    if (n == 0) return true;
    in_.seekg(static_cast<std::streamoff>(pos_ + n), std::ios::beg);
    if (!in_) {
      ok_ = false;
      return false;
    }
    pos_ += n;
    return true;
  }

  bool read_at(uint64_t offset, void* dst, size_t n) {
    if (!ok_ || offset + n > file_size_) {
      return false;
    }
    in_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!in_.read(static_cast<char*>(dst), static_cast<std::streamsize>(n))) {
      ok_ = false;
      return false;
    }
    in_.seekg(static_cast<std::streamoff>(pos_), std::ios::beg);
    return static_cast<bool>(in_);
  }

  uint8_t read_u8() {
    uint8_t v = 0;
    read_into(&v, 1);
    return v;
  }

  uint16_t read_u16() {
    std::array<uint8_t, 2> b{};
    if (!read_into(b.data(), 2)) return 0;
    return static_cast<uint16_t>(b[0]) | (static_cast<uint16_t>(b[1]) << 8);
  }

  int16_t read_i16() { return static_cast<int16_t>(read_u16()); }

  uint32_t read_u32() {
    std::array<uint8_t, 4> b{};
    if (!read_into(b.data(), 4)) return 0;
    return static_cast<uint32_t>(b[0]) |
           (static_cast<uint32_t>(b[1]) << 8) |
           (static_cast<uint32_t>(b[2]) << 16) |
           (static_cast<uint32_t>(b[3]) << 24);
  }

  int32_t read_i32() { return static_cast<int32_t>(read_u32()); }

  std::string read_fixed_cstr(size_t n) {
    std::vector<uint8_t> buf(n);
    if (!read_into(buf.data(), n)) return {};
    auto it = std::find(buf.begin(), buf.end(), uint8_t{0});
    const size_t len = static_cast<size_t>(it - buf.begin());
    return cp932_to_utf8(std::string_view(reinterpret_cast<const char*>(buf.data()), len));
  }

 private:
  std::ifstream in_;
  uint64_t file_size_ = 0;
  uint64_t pos_ = 0;
  bool ok_ = true;
};

bool parse_wav_stream_header(FileStreamReader& r, WavStreamRef& ref) {
  if (ref.byte_size < 44) return false;
  // Read up to 4 KiB header window without loading multi-MB PCM payloads
  const size_t peek_len = std::min<size_t>(ref.byte_size, 4096);
  std::vector<uint8_t> hdr(peek_len);
  if (!r.read_at(ref.byte_offset, hdr.data(), peek_len)) {
    return false;
  }
  if (std::memcmp(hdr.data(), "RIFF", 4) != 0 || std::memcmp(hdr.data() + 8, "WAVE", 4) != 0) {
    return false;
  }

  size_t off = 12;
  bool got_fmt = false;
  bool got_data = false;
  while (off + 8 <= hdr.size()) {
    const uint32_t csz = static_cast<uint32_t>(hdr[off + 4]) |
                         (static_cast<uint32_t>(hdr[off + 5]) << 8) |
                         (static_cast<uint32_t>(hdr[off + 6]) << 16) |
                         (static_cast<uint32_t>(hdr[off + 7]) << 24);
    const size_t payload_off = off + 8;
    if (std::memcmp(hdr.data() + off, "fmt ", 4) == 0 && csz >= 16 && payload_off + 16 <= hdr.size()) {
      const auto u16_at = [&](size_t p) -> uint16_t {
        return static_cast<uint16_t>(hdr[p]) | (static_cast<uint16_t>(hdr[p + 1]) << 8);
      };
      const auto u32_at = [&](size_t p) -> uint32_t {
        return static_cast<uint32_t>(hdr[p]) |
               (static_cast<uint32_t>(hdr[p + 1]) << 8) |
               (static_cast<uint32_t>(hdr[p + 2]) << 16) |
               (static_cast<uint32_t>(hdr[p + 3]) << 24);
      };
      ref.format_tag = static_cast<WavFormatTag>(u16_at(payload_off));
      ref.channels = u16_at(payload_off + 2);
      ref.sample_rate = u32_at(payload_off + 4);
      ref.bits_per_sample = u16_at(payload_off + 14);
      got_fmt = true;
    } else if (std::memcmp(hdr.data() + off, "data", 4) == 0) {
      ref.data_offset = ref.byte_offset + payload_off;
      ref.data_size = csz;
      got_data = true;
      break;
    }
    const size_t padded = static_cast<size_t>(csz) + (csz & 1U);
    if (payload_off + padded > hdr.size()) {
      // Handle rare chunks past the initial 4 KiB window by scanning from file directly
      uint64_t file_off = ref.byte_offset + payload_off + padded;
      const uint64_t end_off = ref.byte_offset + ref.byte_size;
      while (file_off + 8 <= end_off) {
        std::array<uint8_t, 8> chdr{};
        if (!r.read_at(file_off, chdr.data(), 8)) break;
        const uint32_t fcsz = static_cast<uint32_t>(chdr[4]) |
                              (static_cast<uint32_t>(chdr[5]) << 8) |
                              (static_cast<uint32_t>(chdr[6]) << 16) |
                              (static_cast<uint32_t>(chdr[7]) << 24);
        if (std::memcmp(chdr.data(), "data", 4) == 0) {
          ref.data_offset = file_off + 8;
          ref.data_size = fcsz;
          got_data = true;
          break;
        }
        file_off += 8 + static_cast<uint64_t>(fcsz) + (fcsz & 1U);
      }
      break;
    }
    off = payload_off + padded;
  }
  return got_fmt && got_data;
}

bool read_common_bank(FileStreamReader& r, const std::string& path, CommonBank& bank) {
  bank.source_path = path;
  std::array<uint8_t, 12> magic_buf{};
  if (!r.read_into(magic_buf.data(), 12)) return false;

  const std::string_view prefix(reinterpret_cast<const char*>(magic_buf.data()), 7);
  if (prefix != "2DKGT2K" && prefix != "2DKGT2G") {
    return false;
  }
  size_t magic_len = 0;
  while (magic_len < 12 && magic_buf[magic_len] != 0) ++magic_len;
  bank.magic.assign(reinterpret_cast<const char*>(magic_buf.data()), magic_len);

  bank.loaded_flags = r.read_u32();
  bank.internal_name = r.read_fixed_cstr(256);

  const uint32_t skill_cnt = r.read_u32();
  if (!r.ok() || skill_cnt > 0x400U) return false;
  bank.skills.resize(skill_cnt);
  for (uint32_t i = 0; i < skill_cnt; ++i) {
    bank.skills[i].name = r.read_fixed_cstr(32);
    bank.skills[i].start_block = r.read_u16();
    (void)r.read_u8();  // reserved 0
    bank.skills[i].type = r.read_u32();
  }

  const int32_t block_cnt = r.read_i32();
  if (!r.ok() || block_cnt < 0 || block_cnt > 0x10000) return false;
  bank.blocks.resize(static_cast<size_t>(block_cnt));
  for (int32_t i = 0; i < block_cnt; ++i) {
    if (!r.read_into(bank.blocks[static_cast<size_t>(i)].raw.data(), 16)) return false;
  }

  const uint32_t img_cnt = r.read_u32();
  if (!r.ok() || img_cnt > 0x2000U) return false;
  bank.images.resize(img_cnt);
  for (uint32_t i = 0; i < img_cnt; ++i) {
    (void)r.read_u32();  // runtime_ptr
    ImageMeta& m = bank.images[i];
    m.width = r.read_u32();
    m.height = r.read_u32();
    m.palette_type = r.read_u32();
    m.packed_size = r.read_u32();
    m.payload_offset = r.tell();
    if (!r.ok()) return false;

    const uint64_t skip_bytes =
        (m.packed_size != 0)
            ? static_cast<uint64_t>(m.packed_size)
            : ((m.width != 0 && m.height != 0)
                   ? (static_cast<uint64_t>(m.width) * m.height + (m.palette_type == 1 ? 0x400ULL : 0ULL))
                   : 0ULL);
    if (!r.skip(skip_bytes)) return false;
  }

  for (size_t p = 0; p < kMaxPalettes; ++p) {
    std::array<uint8_t, 0x420> pal_buf{};
    if (!r.read_into(pal_buf.data(), pal_buf.size())) return false;
    for (size_t c = 0; c < kPaletteColors; ++c) {
      bank.global_palettes[p].colors[c] = PaletteEntry{
          pal_buf[c * 4 + 0],
          pal_buf[c * 4 + 1],
          pal_buf[c * 4 + 2],
          pal_buf[c * 4 + 3],
      };
    }
  }

  const int32_t snd_cnt = r.read_i32();
  if (!r.ok() || snd_cnt < 0 || snd_cnt > 0x100) return false;
  bank.sounds.resize(static_cast<size_t>(snd_cnt));
  for (int32_t i = 0; i < snd_cnt; ++i) {
    (void)r.read_u32();  // runtime_ptr
    WavStreamRef& s = bank.sounds[static_cast<size_t>(i)];
    s.file_path = path;
    s.name = r.read_fixed_cstr(32);
    s.byte_size = r.read_u32();
    const uint8_t flags = r.read_u8();
    (void)r.read_u8();  // cdda_track
    s.loop_flag = (flags & 0x10U) != 0U;
    s.byte_offset = r.tell();
    if (!r.ok()) return false;

    if (s.byte_size > 0) {
      if ((flags & 0x03U) != 1U) return false;
      if (!parse_wav_stream_header(r, s)) return false;
      if (!r.skip(s.byte_size)) return false;
    }
  }

  (void)r.read_u32();  // common_tail
  return r.ok();
}

std::string trim_ascii(std::string_view sv) {
  size_t b = 0;
  while (b < sv.size() && (sv[b] == ' ' || sv[b] == '\t' || sv[b] == '\r' || sv[b] == '\n')) ++b;
  size_t e = sv.size();
  while (e > b && (sv[e - 1] == ' ' || sv[e - 1] == '\t' || sv[e - 1] == '\r' || sv[e - 1] == '\n')) --e;
  return std::string(sv.substr(b, e - b));
}

int32_t parse_int_or(std::string_view s, int32_t fallback) {
  if (s.empty()) return fallback;
  try {
    return std::stoi(std::string(s));
  } catch (...) {
    return fallback;
  }
}

}  // namespace

std::optional<KgtData> AssetLoader::load_kgt(const std::string& path) {
  FileStreamReader r(path);
  KgtData kgt;
  if (!read_common_bank(r, path, kgt.bank)) return std::nullopt;

  for (int i = 0; i < 50; ++i) {
    std::string ch = r.read_fixed_cstr(0x100);
    if (!ch.empty()) kgt.characters.push_back(std::move(ch));
  }
  for (int i = 0; i < 200; ++i) {
    kgt.hit_junction_names[static_cast<size_t>(i)] = r.read_fixed_cstr(0x20);
    kgt.hit_junction_active[static_cast<size_t>(i)] = r.read_u32();
  }
  const uint32_t unk_const = r.read_u32();
  if (!r.ok() || unk_const != 2U) return std::nullopt;
  (void)r.read_u8();  // pad1
  kgt.stiff_hit = r.read_u8();
  kgt.stiff_guard = r.read_u8();
  kgt.stiff_offset = r.read_u8();

  for (int i = 0; i < 50; ++i) {
    std::string st = r.read_fixed_cstr(0x100);
    if (!st.empty()) kgt.stages.push_back(std::move(st));
  }
  for (int i = 0; i < 100; ++i) {
    std::string dm = r.read_fixed_cstr(0x100);
    if (!dm.empty()) kgt.demos.push_back(std::move(dm));
  }

  if (!r.read_into(kgt.screens.data(), kgt.screens.size())) return std::nullopt;
  kgt.base_flags = r.read_u8();
  if (!r.skip(3)) return std::nullopt;

  for (int i = 0; i < 200; ++i) {
    kgt.common_image_names[static_cast<size_t>(i)] = r.read_fixed_cstr(0x20);
  }
  for (size_t i = 0; i < kgt.builtin_skills.size(); ++i) {
    kgt.builtin_skills[i] = r.read_u16();
  }
  if (!r.skip(0x38)) return std::nullopt;

  kgt.selection_screen.char_start_x = r.read_u16();
  kgt.selection_screen.char_start_y = r.read_u16();
  kgt.selection_screen.dist_x = r.read_u16();
  kgt.selection_screen.dist_y = r.read_u16();
  kgt.selection_screen.columns = r.read_u16();
  kgt.selection_screen.rows = r.read_u16();
  kgt.selection_screen.p1_cursor_x = r.read_u16();
  kgt.selection_screen.p1_cursor_y = r.read_u16();
  kgt.selection_screen.p1_team_dist_x = r.read_i16();
  kgt.selection_screen.p1_team_dist_y = r.read_i16();
  kgt.selection_screen.p2_cursor_x = r.read_u16();
  kgt.selection_screen.p2_cursor_y = r.read_u16();
  kgt.selection_screen.p2_team_dist_x = r.read_i16();
  kgt.selection_screen.p2_team_dist_y = r.read_i16();

  if (!r.read_into(kgt.char_enable_flags.data(), kgt.char_enable_flags.size())) return std::nullopt;
  if (!r.skip(946)) return std::nullopt;
  if (!r.ok() || r.remaining() != 0) return std::nullopt;

  return kgt;
}

std::optional<PlayerData> AssetLoader::load_player(const std::string& path) {
  FileStreamReader r(path);
  PlayerData p;
  if (!read_common_bank(r, path, p.bank)) return std::nullopt;

  const int32_t cmd_cnt = r.read_i32();
  if (!r.ok() || cmd_cnt < 0 || cmd_cnt > 100) return std::nullopt;
  p.commands.resize(static_cast<size_t>(cmd_cnt));
  for (int32_t i = 0; i < cmd_cnt; ++i) {
    CommandDef& c = p.commands[static_cast<size_t>(i)];
    c.name = r.read_fixed_cstr(32);
    c.time_window = r.read_u16();
    c.air_skill = r.read_u16();
    c.stand_skill = r.read_u16();
    c.stand_far_skill = r.read_u16();
    c.crouch_skill = r.read_u16();
    for (size_t s = 0; s < 10; ++s) {
      c.steps[s].flags1 = r.read_u8();
      c.steps[s].flags2 = r.read_u8();
    }
    for (size_t s = 0; s < 10; ++s) {
      c.steps[s].amount = r.read_u16();
    }
  }

  const uint32_t hj_cnt = r.read_u32();
  if (!r.ok() || hj_cnt > 200U) return std::nullopt;
  p.hit_junctions.resize(hj_cnt);
  for (uint32_t i = 0; i < hj_cnt; ++i) {
    p.hit_junctions[i].hit_junction = r.read_u16();
    p.hit_junctions[i].spark_skill = r.read_u16();
  }

  const uint32_t ci_cnt = r.read_u32();
  if (!r.ok() || ci_cnt > 200U) return std::nullopt;
  p.common_images.resize(ci_cnt);
  for (uint32_t i = 0; i < ci_cnt; ++i) {
    p.common_images[i].index = r.read_u16();
    p.common_images[i].x = r.read_i16();
    p.common_images[i].y = r.read_i16();
  }

  if (!r.skip(10)) return std::nullopt;
  for (int i = 0; i < 100; ++i) {
    std::string cname = r.read_fixed_cstr(0x20);
    if (cname.empty()) {
      if (!r.skip(0x4F)) return std::nullopt;
      continue;
    }
    CpuCommandDef cpu;
    cpu.name = std::move(cname);
    cpu.air_flags = r.read_u8();
    cpu.probability = r.read_u8();
    cpu.close_dist = r.read_u16();
    cpu.far_dist = r.read_u16();
    if (!r.skip(3)) return std::nullopt;
    for (size_t s = 0; s < 10; ++s) {
      (void)r.read_u8();  // 0
      cpu.steps[s].direction_flag = r.read_u8();
      cpu.steps[s].active_flag = r.read_u8();
      cpu.steps[s].command_index = r.read_u16();
      cpu.steps[s].amount = r.read_u16();
    }
    p.cpu_commands.push_back(std::move(cpu));
  }

  auto& b = p.builtin_skills;
  b.standing = r.read_u16();
  b.forward = r.read_u16();
  b.backward = r.read_u16();
  b.jump_up = r.read_u16();
  b.front_jump = r.read_u16();
  b.back_jump = r.read_u16();
  b.falling = r.read_u16();
  b.mid_crouch = r.read_u16();
  b.crouching = r.read_u16();
  b.stand_from_crouch = r.read_u16();
  b.crouch_advance = r.read_u16();
  b.crouch_retreat = r.read_u16();
  b.turn_standing = r.read_u16();
  b.turn_crouching = r.read_u16();
  b.guard_stand = r.read_u16();
  b.guard_crouch = r.read_u16();
  b.guard_air = r.read_u16();
  b.start = r.read_u16();
  b.victory = r.read_u16();
  b.loss = r.read_u16();
  b.draw = r.read_u16();
  b.char_select_pic = r.read_u16();
  b.stage_face_pic = r.read_u16();
  b.ri = r.read_u16();

  if (!r.skip(0x26)) return std::nullopt;
  p.settings.age = r.read_i32();
  p.settings.gender = r.read_u8();
  if (!r.skip(1740)) return std::nullopt;
  p.settings.side_hp_y = r.read_u16();
  p.settings.interval = r.read_u16();
  p.settings.h_ratio = r.read_u8();
  p.settings.start_pos = r.read_u8();
  p.settings.correct = r.read_u8();
  p.settings.combo = r.read_u8();
  p.settings.guard_button = r.read_u8();
  p.settings.life_gauge_max = r.read_u32();
  p.settings.special_gauge_max = r.read_u32();
  p.settings.special_max_stock = r.read_u32();
  p.settings.flags = r.read_u8();
  if (!r.skip(7)) return std::nullopt;
  p.settings.player_attacks_sp = r.read_i16();
  p.settings.enemy_attacks_sp = r.read_i16();
  p.settings.start_stock = r.read_u32();
  if (!r.skip(3)) return std::nullopt;

  for (size_t i = 0; i < 100; ++i) {
    p.story_entries[i].type = r.read_u8();
    if (!r.read_into(p.story_entries[i].payload.data(), 205)) return std::nullopt;
  }

  if (r.remaining() != 4524) return std::nullopt;
  if (!r.skip(4524)) return std::nullopt;
  if (!r.ok() || r.remaining() != 0) return std::nullopt;
  return p;
}

std::optional<StageData> AssetLoader::load_stage(const std::string& path) {
  FileStreamReader r(path);
  StageData st;
  if (!read_common_bank(r, path, st.bank)) return std::nullopt;
  if (r.remaining() != 0x409) return std::nullopt;
  st.bgm_sound_index = r.read_u16();
  if (!r.skip(1031)) return std::nullopt;
  if (!r.ok() || r.remaining() != 0) return std::nullopt;
  return st;
}

std::optional<DemoData> AssetLoader::load_demo(const std::string& path) {
  FileStreamReader r(path);
  DemoData dm;
  if (!read_common_bank(r, path, dm.bank)) return std::nullopt;
  if (r.remaining() != 0x409) return std::nullopt;
  dm.bgm_sound_index = r.read_u16();
  dm.skip_with_input = (r.read_u16() != 0U);
  (void)r.read_u8();
  dm.time_limit = r.read_u32();
  if (!r.skip(1024)) return std::nullopt;
  if (!r.ok() || r.remaining() != 0) return std::nullopt;
  return dm;
}

GameIni AssetLoader::load_game_ini(const std::string& path) {
  GameIni cfg;
  std::ifstream in(path, std::ios::binary);
  if (!in) return cfg;
  std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const std::string text = cp932_to_utf8(raw);
  size_t pos = 0;
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    if (nl == std::string::npos) nl = text.size();
    const std::string line = trim_ascii(std::string_view(text).substr(pos, nl - pos));
    pos = nl + 1;
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = trim_ascii(std::string_view(line).substr(0, eq));
    const std::string val = trim_ascii(std::string_view(line).substr(eq + 1));
    if (key == "Editor.TestPlay.GameSpeed") cfg.game_speed = parse_int_or(val, cfg.game_speed);
    else if (key == "Editor.TestPlay.time") cfg.time_limit = parse_int_or(val, cfg.time_limit);
    else if (key == "Editor.TestPlay.StageNb") cfg.stage_nb = parse_int_or(val, cfg.stage_nb);
    else if (key == "Editor.TestPlay.VSMode") cfg.vs_mode = parse_int_or(val, cfg.vs_mode);
    else if (key == "Editor.TestPlay.VSSinglePlay") cfg.vs_single_play = parse_int_or(val, cfg.vs_single_play);
    else if (key == "Editor.TestPlay.VSTeamPlay") cfg.vs_team_play = parse_int_or(val, cfg.vs_team_play);
    else if (key == "Editor.TestPlay.HitJudge") cfg.hit_judge = parse_int_or(val, cfg.hit_judge);
    else if (key == "Editor.TestPlay.GameInformation") cfg.game_information = parse_int_or(val, cfg.game_information);
    else if (key == "Editor.TestPlay.JoyStick") cfg.joystick_enabled = parse_int_or(val, cfg.joystick_enabled);
  }
  return cfg;
}

HorsiesIni AssetLoader::load_horsies_ini(const std::string& path) {
  HorsiesIni cfg;
  std::ifstream in(path, std::ios::binary);
  if (!in) return cfg;
  std::string line;
  while (std::getline(in, line)) {
    const std::string t = trim_ascii(line);
    const size_t eq = t.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = trim_ascii(std::string_view(t).substr(0, eq));
    const std::string val = trim_ascii(std::string_view(t).substr(eq + 1));
    if (key.size() == 3 && key[0] == 'p' && key[1] == 'l' && key[2] >= '1' && key[2] <= '8') {
      const size_t idx = static_cast<size_t>(key[2] - '1');
      cfg.pal_specs[idx] = val;
    }
  }
  return cfg;
}

}  // namespace fm2k
