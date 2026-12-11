#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "fm2k/types.hpp"

namespace fm2k {

/// 4-byte palette entry in file order: [B, G, R, flag].
struct PaletteEntry {
  uint8_t b = 0;
  uint8_t g = 0;
  uint8_t r = 0;
  uint8_t flag = 0;
};

struct Palette256 {
  std::array<PaletteEntry, kPaletteColors> colors{};
};

enum class Opcode : uint8_t {
  Settings = 0,
  M = 1,
  DS = 2,
  S = 3,
  O = 4,
  E = 5,
  RC = 7,
  SF = 9,
  SG = 10,
  SC = 11,
  I = 12,
  EB = 14,
  GS = 16,
  GL = 17,
  RP = 20,
  GC = 21,
  DB = 22,
  R = 23,
  FA = 24,
  FD = 25,
  PS = 26,
  C = 30,
  V = 31,
  Rnd = 32,
  COLOR = 35,
  COM = 36,
  AI = 37,
  E_Alias = 41,
};

struct CodeBlock {
  std::array<uint8_t, 16> raw{};

  Opcode opcode() const { return static_cast<Opcode>(raw[0]); }
  uint8_t u8(size_t i) const { return raw[i]; }
  int8_t i8(size_t i) const { return static_cast<int8_t>(raw[i]); }
  uint16_t u16(size_t i) const {
    return static_cast<uint16_t>(raw[i]) | (static_cast<uint16_t>(raw[i + 1]) << 8);
  }
  int16_t i16(size_t i) const { return static_cast<int16_t>(u16(i)); }
};

struct SkillRecord {
  std::string name;
  uint16_t start_block = 0;
  uint32_t type = 0;
};

struct ImageMeta {
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t palette_type = 0;  // 0 = global palette, 1 = embedded 0x400B private palette
  uint32_t packed_size = 0;   // 0 = uncompressed, >0 = RLE stream
  uint64_t payload_offset = 0;
};

struct DecodedImage {
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t palette_type = 0;
  std::optional<Palette256> private_palette;
  std::vector<uint8_t> pixels;  // width * height 8-bit indices (0 = transparent)
};

enum class WavFormatTag : uint16_t {
  Pcm = 0x0001,
  IeeeFloat = 0x0003,
  Extensible = 0xFFFE,
};

/// File-offset audio reference enabling zero-copy / streaming playback from large .stage/.demo files.
struct WavStreamRef {
  std::string file_path;
  std::string name;
  uint64_t byte_offset = 0;   // offset of RIFF header inside file_path
  uint32_t byte_size = 0;     // total RIFF payload size
  WavFormatTag format_tag = WavFormatTag::Pcm;
  uint16_t channels = 0;
  uint32_t sample_rate = 0;
  uint16_t bits_per_sample = 0;
  uint64_t data_offset = 0;   // offset of PCM 'data' chunk inside file_path
  uint32_t data_size = 0;
  bool loop_flag = false;     // Sound flags & 0x10
};

struct CommonBank {
  std::string source_path;
  std::string magic;
  uint32_t loaded_flags = 0;
  std::string internal_name;
  std::vector<SkillRecord> skills;
  std::vector<CodeBlock> blocks;
  std::vector<ImageMeta> images;
  std::array<Palette256, kMaxPalettes> global_palettes{};
  std::vector<WavStreamRef> sounds;
};

struct CommandStepDef {
  uint8_t flags1 = 0;  // bits 0..3 = direction (0..13), bits 4..7 = A,B,C,D
  uint8_t flags2 = 0;  // b0=E, b1=F, b4=Continue, b5=Active, bits 6..7 = StepType (0..3)
  uint16_t amount = 0;
};

struct CommandDef {
  std::string name;
  uint16_t time_window = 0;
  uint16_t air_skill = 0;
  uint16_t stand_skill = 0;
  uint16_t stand_far_skill = 0;
  uint16_t crouch_skill = 0;
  std::array<CommandStepDef, 10> steps{};
};

struct CpuCommandStepDef {
  uint8_t direction_flag = 0;
  uint8_t active_flag = 0;
  uint16_t command_index = 0;
  uint16_t amount = 0;
};

struct CpuCommandDef {
  std::string name;
  uint8_t air_flags = 0;
  uint8_t probability = 0;
  uint16_t close_dist = 0;
  uint16_t far_dist = 0;
  std::array<CpuCommandStepDef, 10> steps{};
};

struct HitJunctionSkillRef {
  uint16_t hit_junction = 0;
  uint16_t spark_skill = 0;
};

struct CommonImageRef {
  uint16_t index = 0;
  int16_t x = 0;
  int16_t y = 0;
};

struct PlayerBuiltInSkills {
  uint16_t standing = 0;
  uint16_t forward = 0;
  uint16_t backward = 0;
  uint16_t jump_up = 0;
  uint16_t front_jump = 0;
  uint16_t back_jump = 0;
  uint16_t falling = 0;
  uint16_t mid_crouch = 0;
  uint16_t crouching = 0;
  uint16_t stand_from_crouch = 0;
  uint16_t crouch_advance = 0;
  uint16_t crouch_retreat = 0;
  uint16_t turn_standing = 0;
  uint16_t turn_crouching = 0;
  uint16_t guard_stand = 0;
  uint16_t guard_crouch = 0;
  uint16_t guard_air = 0;
  uint16_t start = 0;
  uint16_t victory = 0;
  uint16_t loss = 0;
  uint16_t draw = 0;
  uint16_t char_select_pic = 0;
  uint16_t stage_face_pic = 0;
  uint16_t ri = 0;
};

struct PlayerSettings {
  int32_t age = 0;
  uint8_t gender = 0;
  uint16_t side_hp_y = 0;
  uint16_t interval = 0;
  uint8_t h_ratio = 0;
  uint8_t start_pos = 0;
  uint8_t correct = 0;       // combo scaling pct
  uint8_t combo = 0;
  uint8_t guard_button = 0;
  uint32_t life_gauge_max = 0;
  uint32_t special_gauge_max = 0;
  uint32_t special_max_stock = 0;
  uint8_t flags = 0;         // b0=NeutralGuard, b1=AirGuard, b3=GuardWithButton/NoAutoTurn
  int16_t player_attacks_sp = 0;
  int16_t enemy_attacks_sp = 0;
  uint32_t start_stock = 0;
};

struct StoryEntry {
  uint8_t type = 0;  // 0=empty, 1=fight, 2=demo, 3=jump, 4=end
  std::array<uint8_t, 205> payload{};
};

struct SelectionScreenSettings {
  uint16_t char_start_x = 0;
  uint16_t char_start_y = 0;
  uint16_t dist_x = 0;
  uint16_t dist_y = 0;
  uint16_t columns = 0;
  uint16_t rows = 0;
  uint16_t p1_cursor_x = 0;
  uint16_t p1_cursor_y = 0;
  int16_t p1_team_dist_x = 0;
  int16_t p1_team_dist_y = 0;
  uint16_t p2_cursor_x = 0;
  uint16_t p2_cursor_y = 0;
  int16_t p2_team_dist_x = 0;
  int16_t p2_team_dist_y = 0;
};

struct KgtData {
  CommonBank bank;
  std::vector<std::string> characters;  // up to 50 stems
  std::vector<std::string> stages;      // up to 50 stems
  std::vector<std::string> demos;       // up to 100 stems
  std::array<std::string, 200> hit_junction_names{};
  std::array<uint32_t, 200> hit_junction_active{};
  std::array<std::string, 200> common_image_names{};
  uint8_t stiff_hit = 0;
  uint8_t stiff_guard = 0;
  uint8_t stiff_offset = 0;
  std::array<uint8_t, 8> screens{};     // title, 1p_cpu, 1p_2p, team, gameover, opening, spare0, spare1
  uint8_t base_flags = 0;
  std::array<uint16_t, 104> builtin_skills{};
  SelectionScreenSettings selection_screen{};
  std::array<uint8_t, 50> char_enable_flags{};  // b0=Story, b1=VS
};

struct PlayerData {
  CommonBank bank;
  std::vector<CommandDef> commands;
  std::vector<HitJunctionSkillRef> hit_junctions;
  std::vector<CommonImageRef> common_images;
  std::vector<CpuCommandDef> cpu_commands;
  PlayerBuiltInSkills builtin_skills{};
  PlayerSettings settings{};
  std::array<StoryEntry, 100> story_entries{};
};

struct StageData {
  CommonBank bank;
  uint16_t bgm_sound_index = 0;
};

struct DemoData {
  CommonBank bank;
  uint16_t bgm_sound_index = 0;
  bool skip_with_input = false;
  uint32_t time_limit = 0;
};

struct GameIni {
  int32_t game_speed = 7;
  int32_t time_limit = 99;
  int32_t stage_nb = 6;
  int32_t vs_mode = 0;
  int32_t vs_single_play = 2;
  int32_t vs_team_play = 2;
  int32_t hit_judge = 0;
  int32_t game_information = 0;
  int32_t joystick_enabled = 0;
};

struct HorsiesIni {
  std::array<std::string, kMaxPalettes> pal_specs{
      "A", "B", "C", "D", "E", "F", "AB", "BC"};
};

/// Decodes FM2K 4-mode RLE stream (matches KGT2nd_GAME.EXe @ 0x4140c0).
bool decode_sprite_rle(std::span<const uint8_t> src, size_t dst_size, std::vector<uint8_t>& out);

/// Bounded-RAM LRU decoded sprite cache for RK3326 (1 GB RAM limit).
class SpriteCache {
 public:
  explicit SpriteCache(size_t max_bytes = 64u * 1024u * 1024u) : max_bytes_(max_bytes) {}

  const DecodedImage* get_or_decode(const CommonBank& bank, uint32_t image_index);
  std::shared_ptr<const DecodedImage> get_or_decode_shared(const CommonBank& bank, uint32_t image_index);
  void clear();
  size_t bytes_used() const { return bytes_used_; }

 private:
  struct Key {
    std::string path;
    uint32_t index = 0;
    bool operator==(const Key&) const = default;
  };
  struct KeyHash {
    size_t operator()(const Key& k) const noexcept;
  };

  size_t max_bytes_;
  size_t bytes_used_ = 0;
  std::list<std::pair<Key, std::shared_ptr<const DecodedImage>>> lru_;
  std::unordered_map<Key, std::list<std::pair<Key, std::shared_ptr<const DecodedImage>>>::iterator, KeyHash> index_;
};

class AssetLoader {
 public:
  static std::optional<KgtData> load_kgt(const std::string& path);
  static std::optional<PlayerData> load_player(const std::string& path);
  static std::optional<StageData> load_stage(const std::string& path);
  static std::optional<DemoData> load_demo(const std::string& path);
  static GameIni load_game_ini(const std::string& path);
  static HorsiesIni load_horsies_ini(const std::string& path);
};

}  // namespace fm2k
