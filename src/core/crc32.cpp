#include "fm2k/core.hpp"

#include <array>

namespace fm2k {

namespace {

constexpr std::array<uint32_t, 256> make_crc32_table() {
  std::array<uint32_t, 256> t{};
  for (uint32_t i = 0; i < 256; ++i) {
    uint32_t c = i;
    for (int k = 0; k < 8; ++k) {
      c = (c & 1U) ? (0xEDB88320U ^ (c >> 1)) : (c >> 1);
    }
    t[i] = c;
  }
  return t;
}

inline constexpr auto kCrc32Table = make_crc32_table();

}  // namespace

uint32_t crc32_ieee(std::span<const uint8_t> data) {
  uint32_t crc = 0xFFFFFFFFU;
  for (uint8_t b : data) {
    crc = kCrc32Table[(crc ^ b) & 0xFFU] ^ (crc >> 8);
  }
  return crc ^ 0xFFFFFFFFU;
}

}  // namespace fm2k
