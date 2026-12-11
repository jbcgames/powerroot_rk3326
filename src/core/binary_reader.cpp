#include "fm2k/core.hpp"

#include <algorithm>

namespace fm2k {

bool BinaryReader::require(size_t n) {
  if (!ok_ || n > remaining()) {
    ok_ = false;
    return false;
  }
  return true;
}

bool BinaryReader::seek(size_t offset) {
  if (offset > data_.size()) {
    ok_ = false;
    return false;
  }
  off_ = offset;
  return true;
}

bool BinaryReader::skip(size_t count) {
  if (!require(count)) {
    return false;
  }
  off_ += count;
  return true;
}

uint8_t BinaryReader::read_u8() {
  if (!require(1)) return 0;
  return data_[off_++];
}

int8_t BinaryReader::read_i8() {
  return static_cast<int8_t>(read_u8());
}

uint16_t BinaryReader::read_u16() {
  if (!require(2)) return 0;
  const uint16_t v = static_cast<uint16_t>(data_[off_]) |
                     (static_cast<uint16_t>(data_[off_ + 1]) << 8);
  off_ += 2;
  return v;
}

int16_t BinaryReader::read_i16() {
  return static_cast<int16_t>(read_u16());
}

uint32_t BinaryReader::read_u32() {
  if (!require(4)) return 0;
  const uint32_t v = static_cast<uint32_t>(data_[off_]) |
                     (static_cast<uint32_t>(data_[off_ + 1]) << 8) |
                     (static_cast<uint32_t>(data_[off_ + 2]) << 16) |
                     (static_cast<uint32_t>(data_[off_ + 3]) << 24);
  off_ += 4;
  return v;
}

int32_t BinaryReader::read_i32() {
  return static_cast<int32_t>(read_u32());
}

std::span<const uint8_t> BinaryReader::read_bytes(size_t count) {
  if (!require(count)) return {};
  auto view = data_.subspan(off_, count);
  off_ += count;
  return view;
}

std::string BinaryReader::read_fixed_cstr(size_t field_bytes) {
  auto raw = read_bytes(field_bytes);
  if (!ok_) return {};
  auto it = std::find(raw.begin(), raw.end(), uint8_t{0});
  const size_t len = static_cast<size_t>(it - raw.begin());
  return cp932_to_utf8(
      std::string_view(reinterpret_cast<const char*>(raw.data()), len));
}

}  // namespace fm2k
