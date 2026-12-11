#include "fm2k/formats.hpp"

#include <algorithm>
#include <cstring>

namespace fm2k {

bool decode_sprite_rle(std::span<const uint8_t> src, size_t dst_size, std::vector<uint8_t>& out) {
  out.assign(dst_size, 0);
  size_t pos = 0;
  size_t pos2 = 0;
  const size_t n = src.size();

  while (pos < n && pos2 < dst_size) {
    const uint8_t ctrl = src[pos];
    const uint8_t mode = ctrl >> 6;
    uint32_t cnt = ctrl & 0x3FU;

    if (cnt == 0U) {
      ++pos;
      if (pos >= n) return false;
      cnt = src[pos];
      if (cnt != 0U) {
        cnt += 0x3FU;
      } else {
        if (pos + 3 >= n) return false;
        cnt = static_cast<uint32_t>(src[pos + 1]) |
              (static_cast<uint32_t>(src[pos + 2]) << 8) |
              (static_cast<uint32_t>(src[pos + 3]) << 16);
        cnt += 0x13FU;
        pos += 3;
      }
    }

    switch (mode) {
      case 0: {
        // Zero run (buffer is already zero-initialized)
        const size_t step = std::min<size_t>(cnt, dst_size - pos2);
        pos2 += step;
        break;
      }
      case 1: {
        // Literal copy
        const size_t avail_dst = dst_size - pos2;
        const size_t avail_src = (pos + 1 <= n) ? (n - (pos + 1)) : 0;
        const size_t take = std::min({static_cast<size_t>(cnt), avail_dst, avail_src});
        if (take > 0) {
          std::memcpy(out.data() + pos2, src.data() + pos + 1, take);
          pos2 += take;
        }
        pos += cnt;
        if (pos >= n && pos2 < dst_size) return false;
        break;
      }
      case 2: {
        // Repeated byte fill
        ++pos;
        if (pos >= n) return false;
        const uint8_t val = src[pos];
        const size_t step = std::min<size_t>(cnt, dst_size - pos2);
        std::memset(out.data() + pos2, val, step);
        pos2 += step;
        break;
      }
      case 3: {
        // LZ back-reference (sequential byte copy for overlapping runs)
        ++pos;
        if (pos >= n) return false;
        uint32_t dist = src[pos];
        if (dist == 0U) {
          ++pos;
          if (pos >= n) return false;
          dist = (static_cast<uint32_t>(src[pos]) + 1U) << 8;
          ++pos;
          // Note: outer loop increments pos once more after switch; keep parity with 0x4140c0!
          // Wait: in KGT2nd_GAME.EXe / BaseParser.cs:
          // when dist==0, BaseParser does: pos++; dist=(src[pos]+1)<<8; pos++;
          // and outer loop ends with pos++. Wait: check if read_pos is valid!
        }
        if (dist == 0U || dist > pos2) return false;
        size_t read_pos = pos2 - dist;
        for (uint32_t i = 0; i < cnt && pos2 < dst_size; ++i) {
          if (read_pos >= dst_size) return false;
          out[pos2++] = out[read_pos++];
        }
        break;
      }
    }

    ++pos;
  }

  return pos2 == dst_size;
}

}  // namespace fm2k
