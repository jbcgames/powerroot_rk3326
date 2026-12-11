#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "bgm_streamer.hpp"
#include "fm2k/audio.hpp"

namespace fm2k::audio {

/// Thread-safe software PCM mixer implementing IAudioMixer with zero-RAM BGM streaming
/// and bounded-memory SFX voice caching.
class SoftwareAudioMixer final : public IAudioMixer {
 public:
  explicit SoftwareAudioMixer(const AudioConfig& config = {});
  ~SoftwareAudioMixer() override = default;

  void play_sfx(const WavStreamRef& ref, uint32_t sound_id) override;
  void play_bgm(const WavStreamRef& ref) override;
  void stop_bgm() override;
  void stop_all() override;
  void mix_s16(int16_t* out_interleaved_s16, size_t frames) override;

  /// Plays an already-decoded stereo S16 SFX clip directly (useful for unit tests).
  void play_pcm_sfx(std::shared_ptr<const std::vector<int16_t>> pcm_stereo_s16, uint32_t sound_id);

  void set_bgm_volume(float volume);
  void set_sfx_volume(float volume);
  void set_paused(bool paused);

  size_t active_sfx_count() const;
  bool is_bgm_active() const;

 private:
  struct SfxVoice {
    std::shared_ptr<const std::vector<int16_t>> pcm;
    size_t frame_cursor = 0;
    uint64_t age_seq = 0;
    uint32_t sound_id = 0;
    bool active = false;
  };

  struct CacheKey {
    std::string file_path;
    uint64_t byte_offset = 0;
    uint32_t byte_size = 0;

    bool operator==(const CacheKey& o) const {
      return byte_offset == o.byte_offset && byte_size == o.byte_size &&
             file_path == o.file_path;
    }
  };

  struct CacheKeyHash {
    size_t operator()(const CacheKey& k) const;
  };

  std::shared_ptr<const std::vector<int16_t>> get_or_decode_sfx(const WavStreamRef& ref);

  AudioConfig config_;
  mutable std::mutex mutex_;
  BgmStreamer bgm_;
  static constexpr uint32_t kStreamedSfxThresholdBytes = 4u * 1024u * 1024u;
  static constexpr size_t kMaxStreamedSfx = 4;
  std::array<BgmStreamer, kMaxStreamedSfx> streamed_sfx_{};
  std::array<uint32_t, kMaxStreamedSfx> streamed_sfx_ids_{};
  size_t next_streamed_slot_ = 0;
  std::vector<SfxVoice> voices_;
  std::vector<int32_t> accum_buf_;
  uint64_t next_age_seq_ = 1;
  int32_t bgm_volume_q15_ = 32768;
  int32_t sfx_volume_q15_ = 32768;
  bool paused_ = false;

  // Bounded LRU cache for decoded SFX clips (~16 MiB cap for RK3326 RAM budget)
  static constexpr size_t kMaxCachedSfxBytes = 16u * 1024u * 1024u;
  struct CacheEntry {
    std::shared_ptr<const std::vector<int16_t>> pcm;
    std::list<CacheKey>::iterator lru_it;
  };
  std::list<CacheKey> cache_lru_;
  std::unordered_map<CacheKey, CacheEntry, CacheKeyHash> sfx_cache_;
  size_t cached_sfx_bytes_ = 0;
};

std::unique_ptr<IAudioMixer> create_software_audio_mixer(const AudioConfig& config = {});

}  // namespace fm2k::audio
