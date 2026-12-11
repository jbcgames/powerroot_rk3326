#pragma once

#include <cstddef>
#include <cstdint>

#include "fm2k/formats.hpp"

namespace fm2k {

struct AudioConfig {
  int32_t sample_rate = 44100;
  int32_t channels = 2;
  int32_t max_sfx_voices = 16;
};

class IAudioMixer {
 public:
  virtual ~IAudioMixer() = default;

  /// Trigger an embedded WAV sound effect (supports 16/24-bit PCM, 0xFFFE, 0x0003 float).
  virtual void play_sfx(const WavStreamRef& ref, uint32_t sound_id) = 0;

  /// Start streaming BGM from file_path at byte_offset/data_offset (honors loop_flag).
  virtual void play_bgm(const WavStreamRef& ref) = 0;
  virtual void stop_bgm() = 0;
  virtual void stop_all() = 0;

  /// Mixes stereo S16 frames into out_interleaved_s16 (length = frames * 2).
  virtual void mix_s16(int16_t* out_interleaved_s16, size_t frames) = 0;
};

}  // namespace fm2k
