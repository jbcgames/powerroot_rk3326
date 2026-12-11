#include "audio_mixer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "wav_decoder.hpp"

namespace fm2k::audio {

size_t SoftwareAudioMixer::CacheKeyHash::operator()(const CacheKey& k) const {
  const size_t h1 = std::hash<std::string>{}(k.file_path);
  const size_t h2 = std::hash<uint64_t>{}(k.byte_offset);
  const size_t h3 = std::hash<uint32_t>{}(k.byte_size);
  return h1 ^ (h2 * 0x9e3779b97f4a7c15ULL + 0x9e3779b9 + (h1 << 6) + (h1 >> 2)) ^ h3;
}

SoftwareAudioMixer::SoftwareAudioMixer(const AudioConfig& config)
    : config_(config),
      voices_(static_cast<size_t>(std::max<int32_t>(1, config.max_sfx_voices))) {
  if (config_.sample_rate <= 0) {
    config_.sample_rate = 44100;
  }
  if (config_.channels <= 0) {
    config_.channels = 2;
  }
}

std::shared_ptr<const std::vector<int16_t>> SoftwareAudioMixer::get_or_decode_sfx(
    const WavStreamRef& ref) {
  const CacheKey key{ref.file_path, ref.byte_offset, ref.byte_size};
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = sfx_cache_.find(key);
    if (it != sfx_cache_.end()) {
      cache_lru_.splice(cache_lru_.begin(), cache_lru_, it->second.lru_it);
      return it->second.pcm;
    }
  }

  // Decode from disk outside the audio-thread mutex to avoid blocking mix_s16
  auto decoded = std::make_shared<std::vector<int16_t>>();
  if (!load_wav_ref_to_stereo_s16(ref, config_.sample_rate, *decoded) || decoded->empty()) {
    return nullptr;
  }

  const size_t clip_bytes = decoded->size() * sizeof(int16_t);
  std::lock_guard<std::mutex> lock(mutex_);
  auto existing = sfx_cache_.find(key);
  if (existing != sfx_cache_.end()) {
    return existing->second.pcm;
  }

  if (clip_bytes <= kMaxCachedSfxBytes) {
    while (cached_sfx_bytes_ + clip_bytes > kMaxCachedSfxBytes && !cache_lru_.empty()) {
      const CacheKey& victim_key = cache_lru_.back();
      auto vit = sfx_cache_.find(victim_key);
      if (vit != sfx_cache_.end()) {
        cached_sfx_bytes_ -= vit->second.pcm->size() * sizeof(int16_t);
        sfx_cache_.erase(vit);
      }
      cache_lru_.pop_back();
    }
    cache_lru_.push_front(key);
    sfx_cache_.emplace(key, CacheEntry{decoded, cache_lru_.begin()});
    cached_sfx_bytes_ += clip_bytes;
  }
  return decoded;
}

void SoftwareAudioMixer::play_sfx(const WavStreamRef& ref, uint32_t sound_id) {
  if (ref.loop_flag != 0U || ref.byte_size > kStreamedSfxThresholdBytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t slot = kMaxStreamedSfx;
    for (size_t i = 0; i < kMaxStreamedSfx; ++i) {
      if (streamed_sfx_[i].is_active() && streamed_sfx_ids_[i] == sound_id) {
        slot = i;
        break;
      }
      if (!streamed_sfx_[i].is_active() && slot == kMaxStreamedSfx) {
        slot = i;
      }
    }
    if (slot == kMaxStreamedSfx) {
      slot = next_streamed_slot_;
      next_streamed_slot_ = (next_streamed_slot_ + 1) % kMaxStreamedSfx;
    }
    streamed_sfx_[slot].open(ref, config_.sample_rate);
    streamed_sfx_ids_[slot] = sound_id;
    return;
  }
  auto pcm = get_or_decode_sfx(ref);
  if (pcm) {
    play_pcm_sfx(std::move(pcm), sound_id);
  }
}

void SoftwareAudioMixer::play_pcm_sfx(std::shared_ptr<const std::vector<int16_t>> pcm_stereo_s16,
                                      uint32_t sound_id) {
  if (!pcm_stereo_s16 || pcm_stereo_s16->size() < 2) {
    return;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  SfxVoice* target = nullptr;
  for (auto& v : voices_) {
    if (!v.active) {
      target = &v;
      break;
    }
  }
  if (!target) {
    target = &voices_[0];
    for (auto& v : voices_) {
      if (v.age_seq < target->age_seq) {
        target = &v;
      }
    }
  }
  target->pcm = std::move(pcm_stereo_s16);
  target->frame_cursor = 0;
  target->age_seq = next_age_seq_++;
  target->sound_id = sound_id;
  target->active = true;
}

void SoftwareAudioMixer::play_bgm(const WavStreamRef& ref) {
  std::lock_guard<std::mutex> lock(mutex_);
  for (auto& st : streamed_sfx_) {
    st.close();
  }
  bgm_.open(ref, config_.sample_rate);
}

void SoftwareAudioMixer::stop_bgm() {
  std::lock_guard<std::mutex> lock(mutex_);
  bgm_.close();
  for (auto& st : streamed_sfx_) {
    st.close();
  }
}

void SoftwareAudioMixer::stop_all() {
  std::lock_guard<std::mutex> lock(mutex_);
  bgm_.close();
  for (auto& st : streamed_sfx_) {
    st.close();
  }
  for (auto& v : voices_) {
    v.active = false;
    v.pcm.reset();
    v.frame_cursor = 0;
  }
}

void SoftwareAudioMixer::set_bgm_volume(float volume) {
  std::lock_guard<std::mutex> lock(mutex_);
  const float clamped = std::clamp(volume, 0.0f, 1.0f);
  bgm_volume_q15_ = static_cast<int32_t>(std::lrintf(clamped * 32768.0f));
}

void SoftwareAudioMixer::set_sfx_volume(float volume) {
  std::lock_guard<std::mutex> lock(mutex_);
  const float clamped = std::clamp(volume, 0.0f, 1.0f);
  sfx_volume_q15_ = static_cast<int32_t>(std::lrintf(clamped * 32768.0f));
}

void SoftwareAudioMixer::set_paused(bool paused) {
  std::lock_guard<std::mutex> lock(mutex_);
  paused_ = paused;
}

size_t SoftwareAudioMixer::active_sfx_count() const {
  std::lock_guard<std::mutex> lock(mutex_);
  size_t n = 0;
  for (const auto& v : voices_) {
    if (v.active) {
      ++n;
    }
  }
  for (const auto& st : streamed_sfx_) {
    if (st.is_active()) {
      ++n;
    }
  }
  return n;
}

bool SoftwareAudioMixer::is_bgm_active() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return bgm_.is_active();
}

void SoftwareAudioMixer::mix_s16(int16_t* out_interleaved_s16, size_t frames) {
  if (!out_interleaved_s16 || frames == 0) {
    return;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  if (paused_) {
    std::memset(out_interleaved_s16, 0, frames * 2 * sizeof(int16_t));
    return;
  }

  accum_buf_.assign(frames * 2, 0);

  if (bgm_.is_active()) {
    bgm_.mix_additive_s32(accum_buf_.data(), frames, bgm_volume_q15_);
  }
  for (auto& st : streamed_sfx_) {
    if (st.is_active()) {
      st.mix_additive_s32(accum_buf_.data(), frames, sfx_volume_q15_);
    }
  }

  for (auto& v : voices_) {
    if (!v.active || !v.pcm) {
      continue;
    }
    const size_t total_frames = v.pcm->size() / 2;
    if (v.frame_cursor >= total_frames) {
      v.active = false;
      v.pcm.reset();
      continue;
    }
    const size_t avail = std::min(frames, total_frames - v.frame_cursor);
    const int16_t* src = v.pcm->data() + v.frame_cursor * 2;
    for (size_t i = 0; i < avail; ++i) {
      accum_buf_[i * 2 + 0] += (static_cast<int32_t>(src[i * 2 + 0]) * sfx_volume_q15_) >> 15;
      accum_buf_[i * 2 + 1] += (static_cast<int32_t>(src[i * 2 + 1]) * sfx_volume_q15_) >> 15;
    }
    v.frame_cursor += avail;
    if (v.frame_cursor >= total_frames) {
      v.active = false;
      v.pcm.reset();
    }
  }

  for (size_t i = 0; i < frames * 2; ++i) {
    out_interleaved_s16[i] =
        static_cast<int16_t>(std::clamp<int32_t>(accum_buf_[i], -32768, 32767));
  }
}

std::unique_ptr<IAudioMixer> create_software_audio_mixer(const AudioConfig& config) {
  return std::make_unique<SoftwareAudioMixer>(config);
}

}  // namespace fm2k::audio
