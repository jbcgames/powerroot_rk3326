#include "fm2k/input.hpp"

#include <cstddef>

namespace fm2k {

namespace {

bool match_direction(uint8_t step_dir, uint32_t ring_val) {
  const uint32_t dir4 = ring_val & 0x0FU;
  switch (step_dir) {
    case 0: return true;                         // Free (any direction)
    case 1: return dir4 == 0U;                   // Neutral
    case 2: return dir4 == 2U;                   // Forward
    case 3: return dir4 == 10U;                  // Down-Forward (2 | 8)
    case 4: return dir4 == 8U;                   // Down
    case 5: return dir4 == 9U;                   // Down-Back (1 | 8)
    case 6: return dir4 == 1U;                   // Back
    case 7: return dir4 == 5U;                   // Up-Back (1 | 4)
    case 8: return dir4 == 4U;                   // Up
    case 9: return dir4 == 6U;                   // Up-Forward (2 | 4)
    case 10: return (ring_val & 0x01U) != 0U;    // Any Back
    case 11: return (ring_val & 0x04U) != 0U;    // Any Up
    case 12: return (ring_val & 0x02U) != 0U;    // Any Forward
    case 13: return (ring_val & 0x08U) != 0U;    // Any Down
    default: return false;
  }
}

uint32_t step_button_mask(uint8_t flags1, uint8_t flags2) {
  return (static_cast<uint32_t>(flags2 & 0x03U) << 8) | static_cast<uint32_t>(flags1 & 0xF0U);
}

int32_t initial_quadrant(uint32_t dir4) {
  switch (dir4) {
    case 1:
    case 5: return 3;
    case 2:
    case 10: return 1;
    case 4:
    case 6: return 0;
    case 8:
    case 9: return 2;
    default: return -1;
  }
}

}  // namespace

bool CommandRecognizer::match_player_commands(
    const PlayerData& player,
    const InputRingBuffer& ring,
    int32_t slot,
    int32_t start_cmd_idx,
    bool is_airborne,
    bool is_crouching,
    int32_t abs_dx_px,
    int32_t throw_range_px,
    uint16_t& out_action,
    int32_t& out_matched_cmd_idx) {
  out_action = 0;
  out_matched_cmd_idx = -1;

  if (slot < 0 || slot >= kMaxPlayerSlots || start_cmd_idx < 0) {
    return false;
  }

  const int32_t num_cmds = static_cast<int32_t>(player.commands.size());
  for (int32_t cmd_idx = start_cmd_idx; cmd_idx < num_cmds && cmd_idx < 100; ++cmd_idx) {
    const CommandDef& cmd = player.commands[static_cast<size_t>(cmd_idx)];
    if (cmd.time_window == 0) {
      continue;
    }

    // Find last active step (9 down to 0) where flags2 & 0x20 is set
    int32_t step_idx = 9;
    while ((cmd.steps[static_cast<size_t>(step_idx)].flags2 & 0x20U) == 0U) {
      if (step_idx == 0) {
        return false;  // Matches FUN_00410060 L10917
      }
      --step_idx;
    }

    uint32_t ticks_ago = 0;
    uint32_t rem_window = cmd.time_window;
    bool hold_wait_release = false;
    int32_t cw_q = -1;
    int32_t ccw_q = -1;
    int32_t cw_rem = static_cast<int32_t>(cmd.steps[static_cast<size_t>(step_idx)].amount) << 2;
    int32_t ccw_rem = cw_rem;
    int32_t hold_rem = cw_rem;

    bool matched_all = false;
    while (rem_window > 0U) {
      const CommandStepDef& st = cmd.steps[static_cast<size_t>(step_idx)];
      const uint8_t mode = (st.flags2 >> 6) & 0x03U;
      const uint8_t dir_req = st.flags1 & 0x0FU;
      const uint32_t btn_req = step_button_mask(st.flags1, st.flags2);
      const uint32_t curr = ring.at(slot, ticks_ago);
      const uint32_t prev = ring.at(slot, ticks_ago + 1U);

      bool step_done = false;
      switch (mode) {
        case 0: {  // Exact Press
          const bool dir_ok = match_direction(dir_req, curr);
          const bool btn_ok = (btn_req == 0U) ||
                              ((curr & btn_req) == btn_req && (prev & btn_req) == 0U);
          step_done = dir_ok && btn_ok;
          break;
        }
        case 1: {  // Repeat / Hold + Release
          if (hold_wait_release) {
            if ((curr & 0x3F0U) == 0U) {
              hold_wait_release = false;
            }
          } else {
            const bool dir_ok = match_direction(dir_req, curr);
            const bool btn_ok = (btn_req == 0U) || ((curr & btn_req) == btn_req);
            if (dir_ok && btn_ok) {
              hold_wait_release = true;
              hold_rem -= 4;
              if (hold_rem <= 0) {
                step_done = true;
              }
            }
          }
          break;
        }
        case 2: {  // Charge
          const uint16_t req_ticks = st.amount;
          uint16_t held_cnt = 0;
          while (held_cnt < req_ticks) {
            const uint32_t c_val = ring.at(slot, ticks_ago + held_cnt);
            const bool dir_ok = match_direction(dir_req, c_val);
            const bool btn_ok = (btn_req == 0U) || ((c_val & btn_req) == btn_req);
            if (!dir_ok || !btn_ok) {
              break;
            }
            ++held_cnt;
          }
          step_done = (held_cnt == req_ticks);
          break;
        }
        case 3: {  // 360 / Rotation
          const uint32_t dir4 = curr & 0x0FU;
          if (cw_q < 0 && ccw_q < 0) {
            cw_rem = static_cast<int32_t>(st.amount) << 2;
            ccw_rem = cw_rem;
            cw_q = initial_quadrant(dir4);
            ccw_q = cw_q;
          } else {
            static constexpr uint32_t kCwNextDir[4] = {2U, 8U, 1U, 4U};
            static constexpr uint32_t kCcwNextDir[4] = {1U, 4U, 2U, 8U};
            if (cw_q >= 0 && dir4 == kCwNextDir[cw_q & 3]) {
              ++cw_q;
              --cw_rem;
            }
            if (ccw_q >= 0 && dir4 == kCcwNextDir[ccw_q & 3]) {
              ccw_q += 3;
              --ccw_rem;
            }
            if (cw_rem < 2 || ccw_rem < 2) {
              step_done = true;
            }
          }
          break;
        }
      }

      if (step_done) {
        --step_idx;
        if (step_idx == -1) {
          matched_all = true;
          break;
        }
        hold_rem = static_cast<int32_t>(cmd.steps[static_cast<size_t>(step_idx)].amount);
        cw_rem = hold_rem << 2;
        ccw_rem = cw_rem;
        cw_q = -1;
        ccw_q = -1;
        hold_wait_release = false;
      }

      ++ticks_ago;
      --rem_window;
    }

    if (matched_all) {
      uint16_t skill = 0;
      if (is_airborne) {
        skill = cmd.air_skill;
      } else if (is_crouching) {
        skill = cmd.crouch_skill;
      } else if (abs_dx_px <= throw_range_px) {
        skill = cmd.stand_skill;
      } else {
        skill = cmd.stand_far_skill;
      }
      if (skill != 0U) {
        out_action = skill;
        out_matched_cmd_idx = cmd_idx;
        return true;
      }
    }
  }
  return false;
}

bool CommandRecognizer::match_inline_com(
    const CodeBlock& block,
    const InputRingBuffer& ring,
    int32_t slot) {
  if (slot < 0 || slot >= kMaxPlayerSlots) {
    return false;
  }
  uint32_t rem_window = block.raw[4];
  if (rem_window == 0U) {
    return false;
  }

  int32_t step_idx = 4;
  while ((block.raw[static_cast<size_t>(6 + step_idx * 2)] & 0x20U) == 0U) {
    if (step_idx == 0) {
      return false;
    }
    --step_idx;
  }

  uint32_t ticks_ago = 0;
  while (rem_window > 0U) {
    const uint8_t f1 = block.raw[static_cast<size_t>(5 + step_idx * 2)];
    const uint8_t f2 = block.raw[static_cast<size_t>(6 + step_idx * 2)];
    if ((f2 & 0xC0U) == 0U) {
      const uint32_t curr = ring.at(slot, ticks_ago);
      const uint32_t prev = ring.at(slot, ticks_ago + 1U);
      const uint32_t btn_req = step_button_mask(f1, f2);
      const bool dir_ok = match_direction(f1 & 0x0FU, curr);
      const bool btn_ok = (btn_req == 0U) ||
                          ((curr & btn_req) == btn_req && (prev & btn_req) == 0U);
      if (dir_ok && btn_ok) {
        --step_idx;
        if (step_idx == -1) {
          return true;
        }
      }
    }
    ++ticks_ago;
    --rem_window;
  }
  return false;
}

bool CommandRecognizer::eval_basic_divergence(
    const CodeBlock& block,
    uint32_t current_input,
    int32_t obj_y,
    int32_t floor_y,
    int32_t facing,
    uint8_t char_flags) {
  const uint8_t flags = block.raw[1];
  const bool invert = (flags & 0x01U) != 0U;
  const bool uncond_skip = (flags & 0x02U) != 0U;
  if (uncond_skip) {
    return invert;
  }

  const bool swap_fb = ((char_flags & 0x08U) != 0U) && (facing != 0);
  const uint32_t fwd_bit = swap_fb ? InputBit::Back : InputBit::Forward;
  const uint32_t back_bit = swap_fb ? InputBit::Forward : InputBit::Back;

  bool cond_matched = false;
  switch (block.raw[7]) {
    case 1: cond_matched = (obj_y >= floor_y); break;
    case 2: cond_matched = (obj_y >= floor_y) && ((current_input & InputBit::Down) == 0U); break;
    case 3: cond_matched = (obj_y >= floor_y) && ((current_input & InputBit::Down) != 0U); break;
    case 4: cond_matched = (current_input & fwd_bit) != 0U; break;
    case 5: cond_matched = (current_input & back_bit) != 0U; break;
    case 6: cond_matched = (current_input & InputBit::Up) != 0U; break;
    case 7: cond_matched = (current_input & InputBit::Down) != 0U; break;
    case 8: cond_matched = (current_input & 0x0FU) == 0U; break;
    default: cond_matched = false; break;
  }
  return cond_matched != invert;
}

}  // namespace fm2k
