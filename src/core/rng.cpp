#include "fm2k/core.hpp"

namespace fm2k {

int32_t Msvc6Rng::next() {
  seed = seed * 0x343FDU + 0x269EC3U;
  return static_cast<int32_t>((seed >> 16) & 0x7FFFU);
}

int32_t Msvc6Rng::range_mod(uint16_t max_val) {
  return next() % (static_cast<int32_t>(max_val) + 1);
}

}  // namespace fm2k
