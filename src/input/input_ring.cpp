#include "fm2k/input.hpp"

namespace fm2k {

uint32_t normalize_input_for_facing(uint32_t raw_mask, bool facing_left) {
  if (!facing_left) {
    return raw_mask;
  }
  uint32_t out = raw_mask & ~(InputBit::Back | InputBit::Forward);
  if ((raw_mask & kRawLeft) != 0U) {
    out |= InputBit::Forward;
  }
  if ((raw_mask & kRawRight) != 0U) {
    out |= InputBit::Back;
  }
  return out;
}

void InputRingBuffer::push_tick(const std::array<uint32_t, kMaxPlayerSlots>& slot_masks) {
  const uint32_t prev_head = head_index;
  head_index = (head_index + 1U) & static_cast<uint32_t>(kInputRingSize - 1);

  for (size_t s = 0; s < kMaxPlayerSlots; ++s) {
    const uint32_t curr = slot_masks[s];
    const uint32_t prev = rings[s][prev_head];

    live_masks[s] = curr;
    rings[s][head_index] = curr;
    menu_pressed_masks[s] = (curr ^ prev) & curr;

    // Exact stateless equivalent of FUN_004146d0 (initial delay = 50 ticks, repeat = 5 ticks)
    if (curr == 0U) {
      menu_repeat_masks[s] = 0U;
    } else if (curr != prev) {
      uint32_t m = curr;
      if ((prev & 0x03U) != 0U) m &= ~0x03U;
      if ((prev & 0x0CU) != 0U) m &= ~0x0CU;
      menu_repeat_masks[s] = m;
    } else {
      // Count consecutive ticks this exact mask has been held (up to 56)
      uint32_t held = 1;
      uint32_t idx = prev_head;
      while (held < 56U && rings[s][idx] == curr) {
        ++held;
        idx = (idx - 1U) & static_cast<uint32_t>(kInputRingSize - 1);
      }
      if (held == 51U || (held > 51U && ((held - 51U) % 5U) == 0U)) {
        menu_repeat_masks[s] = curr;
      } else {
        menu_repeat_masks[s] = 0U;
      }
    }
  }
}

uint32_t InputRingBuffer::at(int32_t slot, uint32_t ticks_ago) const {
  if (slot < 0 || slot >= kMaxPlayerSlots) {
    return 0U;
  }
  const uint32_t idx = (head_index - ticks_ago) & static_cast<uint32_t>(kInputRingSize - 1);
  return rings[static_cast<size_t>(slot)][idx];
}

}  // namespace fm2k
