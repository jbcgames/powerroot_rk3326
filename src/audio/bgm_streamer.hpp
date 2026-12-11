#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "fm2k/formats.hpp"
#include "wav_decoder.hpp"

namespace fm2k::audio {

/// Bounded-RAM file-offset BGM streamer (~64 KiB read buffer) supporting looping & resampling.
class BgmStreamer {
 public:
  static constexpr size_t kReadBufferBytes = 65536;

  BgmStreamer() = default;
  ~BgmStreamer();

  BgmStreamer(const BgmStreamer&) = delete;
  BgmStreamer& operator=(const BgmStreamer&) = delete;

  bool open(const WavStreamRef& ref, int32_t target_sample_rate);
  void close();

  bool is_active() const { return active_; }
  const ParsedWavInfo& wav_info() const { return info_; }

  /// Mixes up to `frames` stereo S16 frames additively into `accum_s32` (length = frames * 2)
  /// scaled by `volume_q15` (0..32768). Returns true if still active after mixing.
  bool mix_additive_s32(int32_t* accum_s32, size_t frames, int32_t volume_q15);

 private:
  bool refill_decoded_chunk();
  bool seek_to_data_start();

  std::FILE* fp_ = nullptr;
  ParsedWavInfo info_{};
  bool loop_ = false;
  bool active_ = false;
  int32_t target_rate_ = 44100;
  uint32_t bytes_remaining_ = 0;

  std::vector<uint8_t> raw_buf_;
  std::vector<int16_t> chunk_s16_;
  size_t chunk_frames_ = 0;
  double resamp_pos_ = 0.0;
};

}  // namespace fm2k::audio
