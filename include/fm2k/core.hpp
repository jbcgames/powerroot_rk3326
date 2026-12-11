#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fm2k {

/// Exact MSVC6 rand() LCG matching KGT2nd_GAME.EXe @ 0x00417a22 (seed VA 0x0041fb1c).
struct Msvc6Rng {
  uint32_t seed = 1;

  int32_t next();
  int32_t range_mod(uint16_t max_val);
};

/// Bounds-checked little-endian binary reader.
class BinaryReader {
 public:
  explicit BinaryReader(std::span<const uint8_t> data) : data_(data) {}

  size_t size() const { return data_.size(); }
  size_t tell() const { return off_; }
  size_t remaining() const { return data_.size() - off_; }
  bool ok() const { return ok_; }

  bool seek(size_t offset);
  bool skip(size_t count);

  uint8_t read_u8();
  int8_t read_i8();
  uint16_t read_u16();
  int16_t read_i16();
  uint32_t read_u32();
  int32_t read_i32();
  std::span<const uint8_t> read_bytes(size_t count);
  std::string read_fixed_cstr(size_t field_bytes);

 private:
  bool require(size_t n);

  std::span<const uint8_t> data_;
  size_t off_ = 0;
  bool ok_ = true;
};

/// Case-insensitive path resolver for Linux/RK3326 (e.g. "Modeselect" -> "ModeSelect.player").
class PathResolver {
 public:
  explicit PathResolver(std::string root_dir);

  const std::string& root_dir() const { return root_dir_; }
  std::optional<std::string> resolve(std::string_view relative_name) const;
  std::optional<std::string> resolve_asset(std::string_view stem, std::string_view ext) const;

 private:
  std::string root_dir_;
};

/// IEEE 802.3 CRC32 (matches tools/win_oracle framebuffer CRC32).
uint32_t crc32_ieee(std::span<const uint8_t> data);

/// CP932 (Shift-JIS) -> UTF-8 decoder and codepoint utilities.
std::string cp932_to_utf8(std::string_view cp932);
bool utf8_next_codepoint(std::string_view utf8, size_t& cursor, uint32_t& out_cp);

}  // namespace fm2k
