#include "bgm_streamer.hpp"

#include <algorithm>
#include <cmath>

namespace fm2k::audio {

namespace {

int seek_file_u64(std::FILE* fp, uint64_t offset) {
#if defined(_WIN32)
  return _fseeki64(fp, static_cast<__int64>(offset), SEEK_SET);
#else
  return fseeko(fp, static_cast<off_t>(offset), SEEK_SET);
#endif
}

}  // namespace

BgmStreamer::~BgmStreamer() {
  close();
}

bool BgmStreamer::open(const WavStreamRef& ref, int32_t target_sample_rate) {
  close();
  if (ref.file_path.empty() || target_sample_rate <= 0) {
    return false;
  }

  fp_ = std::fopen(ref.file_path.c_str(), "rb");
  if (!fp_) {
    return false;
  }

  ParsedWavInfo parsed{};
  const uint32_t probe_size = ref.byte_size > 0 ? ref.byte_size : 65536u;
  if (!parse_wav_from_file(fp_, ref.byte_offset, probe_size, parsed)) {
    // Fallback if caller supplied pre-parsed geometry directly
    if (ref.data_offset == 0 || ref.data_size == 0 || ref.sample_rate == 0 ||
        ref.channels == 0 || ref.bits_per_sample == 0) {
      close();
      return false;
    }
    parsed.format_tag = ref.format_tag;
    parsed.subformat_tag =
        (ref.format_tag == WavFormatTag::IeeeFloat) ? 0x0003u : 0x0001u;
    parsed.channels = ref.channels;
    parsed.sample_rate = ref.sample_rate;
    parsed.bits_per_sample = ref.bits_per_sample;
    parsed.block_align = static_cast<uint16_t>(ref.channels * (ref.bits_per_sample / 8));
    parsed.data_offset = ref.data_offset;
    parsed.data_size = ref.data_size;
  }

  if (parsed.block_align == 0 || parsed.data_size < parsed.block_align) {
    close();
    return false;
  }

  info_ = parsed;
  loop_ = ref.loop_flag;
  target_rate_ = target_sample_rate;

  // Align read buffer to exact frame stride so reads never split a sample frame
  const size_t aligned_cap =
      std::max<size_t>(info_.block_align, (kReadBufferBytes / info_.block_align) * info_.block_align);
  raw_buf_.resize(aligned_cap);

  if (!seek_to_data_start()) {
    close();
    return false;
  }

  active_ = true;
  return true;
}

void BgmStreamer::close() {
  if (fp_) {
    std::fclose(fp_);
    fp_ = nullptr;
  }
  active_ = false;
  bytes_remaining_ = 0;
  chunk_frames_ = 0;
  resamp_pos_ = 0.0;
  std::vector<uint8_t>().swap(raw_buf_);
  std::vector<int16_t>().swap(chunk_s16_);
}

bool BgmStreamer::seek_to_data_start() {
  if (!fp_ || seek_file_u64(fp_, info_.data_offset) != 0) {
    return false;
  }
  bytes_remaining_ = (info_.data_size / info_.block_align) * info_.block_align;
  chunk_frames_ = 0;
  resamp_pos_ = 0.0;
  return bytes_remaining_ >= info_.block_align;
}

bool BgmStreamer::refill_decoded_chunk() {
  if (!fp_ || !active_) {
    return false;
  }

  if (bytes_remaining_ < info_.block_align) {
    if (!loop_ || !seek_to_data_start()) {
      active_ = false;
      return false;
    }
  }

  // Preserve the previous trailing frame so linear resampling across chunk boundaries is seamless
  int16_t carry_l = 0;
  int16_t carry_r = 0;
  bool has_carry = false;
  if (chunk_frames_ > 0) {
    carry_l = chunk_s16_[(chunk_frames_ - 1) * 2 + 0];
    carry_r = chunk_s16_[(chunk_frames_ - 1) * 2 + 1];
    has_carry = true;
    resamp_pos_ -= static_cast<double>(chunk_frames_ - 1);
    if (resamp_pos_ < 0.0) {
      resamp_pos_ = 0.0;
    }
  } else {
    resamp_pos_ = 0.0;
  }

  const size_t max_read = std::min<size_t>(raw_buf_.size(), bytes_remaining_);
  const size_t aligned_read = (max_read / info_.block_align) * info_.block_align;
  if (aligned_read < info_.block_align) {
    active_ = false;
    return false;
  }

  const size_t got = std::fread(raw_buf_.data(), 1, aligned_read, fp_);
  const size_t usable_frames = got / info_.block_align;
  if (usable_frames == 0) {
    active_ = false;
    return false;
  }
  bytes_remaining_ -= static_cast<uint32_t>(usable_frames * info_.block_align);

  std::vector<int16_t> decoded;
  convert_frames_to_stereo_s16(info_, raw_buf_.data(), usable_frames, decoded);

  if (has_carry && static_cast<uint32_t>(target_rate_) != info_.sample_rate) {
    chunk_s16_.resize((usable_frames + 1) * 2);
    chunk_s16_[0] = carry_l;
    chunk_s16_[1] = carry_r;
    std::copy(decoded.begin(), decoded.end(), chunk_s16_.begin() + 2);
    chunk_frames_ = usable_frames + 1;
  } else {
    chunk_s16_.swap(decoded);
    chunk_frames_ = usable_frames;
    if (has_carry) {
      resamp_pos_ = 0.0;
    }
  }
  return true;
}

bool BgmStreamer::mix_additive_s32(int32_t* accum_s32, size_t frames, int32_t volume_q15) {
  if (!active_ || frames == 0) {
    return false;
  }

  const bool exact_rate = (static_cast<uint32_t>(target_rate_) == info_.sample_rate);
  const double step = exact_rate ? 1.0
                                 : static_cast<double>(info_.sample_rate) /
                                       static_cast<double>(target_rate_);

  size_t out_idx = 0;
  while (out_idx < frames && active_) {
    if (chunk_frames_ == 0 ||
        (exact_rate && static_cast<size_t>(resamp_pos_) >= chunk_frames_) ||
        (!exact_rate && resamp_pos_ >= static_cast<double>(chunk_frames_ - 1))) {
      if (!refill_decoded_chunk()) {
        break;
      }
    }

    if (exact_rate) {
      size_t src_idx = static_cast<size_t>(resamp_pos_);
      const size_t avail = std::min(frames - out_idx, chunk_frames_ - src_idx);
      for (size_t i = 0; i < avail; ++i) {
        const int32_t l = (static_cast<int32_t>(chunk_s16_[(src_idx + i) * 2 + 0]) * volume_q15) >> 15;
        const int32_t r = (static_cast<int32_t>(chunk_s16_[(src_idx + i) * 2 + 1]) * volume_q15) >> 15;
        accum_s32[(out_idx + i) * 2 + 0] += l;
        accum_s32[(out_idx + i) * 2 + 1] += r;
      }
      resamp_pos_ += static_cast<double>(avail);
      out_idx += avail;
    } else {
      while (out_idx < frames && resamp_pos_ < static_cast<double>(chunk_frames_ - 1)) {
        const size_t i0 = static_cast<size_t>(resamp_pos_);
        const size_t i1 = i0 + 1;
        const double frac = resamp_pos_ - static_cast<double>(i0);
        const double l0 = static_cast<double>(chunk_s16_[i0 * 2 + 0]);
        const double r0 = static_cast<double>(chunk_s16_[i0 * 2 + 1]);
        const double l1 = static_cast<double>(chunk_s16_[i1 * 2 + 0]);
        const double r1 = static_cast<double>(chunk_s16_[i1 * 2 + 1]);
        const int32_t sl = static_cast<int32_t>(std::lrint(l0 + frac * (l1 - l0)));
        const int32_t sr = static_cast<int32_t>(std::lrint(r0 + frac * (r1 - r0)));
        accum_s32[out_idx * 2 + 0] += (sl * volume_q15) >> 15;
        accum_s32[out_idx * 2 + 1] += (sr * volume_q15) >> 15;
        resamp_pos_ += step;
        ++out_idx;
      }
    }
  }

  return active_;
}

}  // namespace fm2k::audio
