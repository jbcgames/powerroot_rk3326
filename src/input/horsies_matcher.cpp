#include "fm2k/input.hpp"

namespace fm2k {

HorsiesPaletteMatcher::HorsiesPaletteMatcher(const HorsiesIni& ini) {
  for (size_t i = 0; i < kMaxPalettes; ++i) {
    masks_[i] = parse_key_mask(ini.pal_specs[i]);
  }
}

uint32_t HorsiesPaletteMatcher::parse_key_mask(std::string_view spec) {
  // Exact mapping from Horsies.dll!ParseKeyMaskString (0x10001290)
  uint32_t mask = 0U;
  for (char ch : spec) {
    switch (ch) {
      case '2':
      case 'v':
        mask |= 0x002U;  // Exact Horsies.dll 0x10001290 bitmask
        break;
      case '4':
      case '<':
        mask |= 0x004U;
        break;
      case '6':
      case '>':
        mask |= 0x008U;
        break;
      case '8':
      case '^':
        mask |= 0x001U;
        break;
      case 'A':
        mask |= InputBit::A;
        break;
      case 'B':
        mask |= InputBit::B;
        break;
      case 'C':
        mask |= InputBit::C;
        break;
      case 'D':
        mask |= InputBit::D;
        break;
      case 'E':
        mask |= InputBit::E;
        break;
      case 'F':
        mask |= InputBit::F;
        break;
      default:
        break;
    }
  }
  return mask;
}

uint32_t HorsiesPaletteMatcher::match_palette(uint32_t input_mask) const {
  // Priority order: pl8 (index 7) down to pl1 (index 0)
  for (int32_t k = kMaxPalettes - 1; k >= 0; --k) {
    const uint32_t m = masks_[static_cast<size_t>(k)];
    if (m != 0U && (input_mask & m) == m) {
      return static_cast<uint32_t>(k);
    }
  }
  return 0U;
}

}  // namespace fm2k
