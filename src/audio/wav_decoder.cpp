#include "wav_decoder.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace fm2k::audio {

namespace {

uint16_t read_u16_le(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t read_u32_le(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

int seek_u64(std::FILE* fp, uint64_t offset) {
#if defined(_WIN32)
  return _fseeki64(fp, static_cast<__int64>(offset), SEEK_SET);
#else
  return fseeko(fp, static_cast<off_t>(offset), SEEK_SET);
#endif
}

int16_t float_to_s16(float v) {
  if (!std::isfinite(v)) {
    return 0;
  }
  const float clamped = std::clamp(v, -1.0f, 1.0f);
  const long scaled = std::lrintf(clamped * 32767.0f);
  return static_cast<int16_t>(std::clamp<long>(scaled, -32768L, 32767L));
}

int16_t decode_sample_to_s16(const uint8_t* p, uint16_t effective_tag, uint16_t bits) {
  if (effective_tag == 0x0003 && bits == 32) {
    float f = 0.0f;
    std::memcpy(&f, p, sizeof(float));
    return float_to_s16(f);
  }
  if (effective_tag == 0x0001) {
    switch (bits) {
      case 8: {
        const int32_t s = static_cast<int32_t>(p[0]) - 128;
        return static_cast<int16_t>(s << 8);
      }
      case 16:
        return static_cast<int16_t>(read_u16_le(p));
      case 24: {
        const int32_t s24 = static_cast<int32_t>(p[0]) |
                            (static_cast<int32_t>(p[1]) << 8) |
                            (static_cast<int32_t>(static_cast<int8_t>(p[2])) << 16);
        return static_cast<int16_t>(s24 >> 8);
      }
      case 32: {
        const int32_t s32 = static_cast<int32_t>(read_u32_le(p));
        return static_cast<int16_t>(s32 >> 16);
      }
      default:
        break;
    }
  }
  return 0;
}

bool parse_fmt_chunk(const uint8_t* fmt_data, uint32_t fmt_size, ParsedWavInfo& out) {
  if (fmt_size < 16) {
    return false;
  }
  const uint16_t tag = read_u16_le(fmt_data + 0);
  out.format_tag = static_cast<WavFormatTag>(tag);
  out.channels = read_u16_le(fmt_data + 2);
  out.sample_rate = read_u32_le(fmt_data + 4);
  out.block_align = read_u16_le(fmt_data + 12);
  out.bits_per_sample = read_u16_le(fmt_data + 14);
  out.subformat_tag = tag;

  if (tag == static_cast<uint16_t>(WavFormatTag::Extensible)) {
    if (fmt_size < 40) {
      return false;
    }
    const uint16_t valid_bits = read_u16_le(fmt_data + 18);
    if (valid_bits != 0 && valid_bits <= out.bits_per_sample) {
      // Keep container bits_per_sample for stride; subformat holds PCM(1) or IEEE_FLOAT(3)
    }
    out.subformat_tag = read_u16_le(fmt_data + 24);
  }

  if (out.channels == 0 || out.channels > 2 || out.sample_rate == 0) {
    return false;
  }
  if (out.subformat_tag != 0x0001 && out.subformat_tag != 0x0003) {
    return false;
  }
  if (out.subformat_tag == 0x0001 &&
      out.bits_per_sample != 8 && out.bits_per_sample != 16 &&
      out.bits_per_sample != 24 && out.bits_per_sample != 32) {
    return false;
  }
  if (out.subformat_tag == 0x0003 && out.bits_per_sample != 32) {
    return false;
  }
  if (out.block_align == 0) {
    out.block_align = static_cast<uint16_t>(out.channels * (out.bits_per_sample / 8));
  }
  return true;
}

void resample_stereo_linear(const int16_t* src, size_t src_frames, uint32_t src_rate,
                            int32_t dst_rate, std::vector<int16_t>& out) {
  if (src_frames == 0 || src_rate == 0 || dst_rate <= 0) {
    out.clear();
    return;
  }
  if (static_cast<uint32_t>(dst_rate) == src_rate) {
    out.assign(src, src + src_frames * 2);
    return;
  }

  const double ratio = static_cast<double>(src_rate) / static_cast<double>(dst_rate);
  const size_t dst_frames = std::max<size_t>(
      1, static_cast<size_t>((static_cast<uint64_t>(src_frames) * static_cast<uint64_t>(dst_rate)) /
                             static_cast<uint64_t>(src_rate)));
  out.resize(dst_frames * 2);

  double pos = 0.0;
  for (size_t i = 0; i < dst_frames; ++i) {
    const size_t i0 = std::min(static_cast<size_t>(pos), src_frames - 1);
    const size_t i1 = std::min(i0 + 1, src_frames - 1);
    const double frac = pos - static_cast<double>(i0);

    const double l0 = static_cast<double>(src[i0 * 2 + 0]);
    const double r0 = static_cast<double>(src[i0 * 2 + 1]);
    const double l1 = static_cast<double>(src[i1 * 2 + 0]);
    const double r1 = static_cast<double>(src[i1 * 2 + 1]);

    const long sl = std::lrint(l0 + frac * (l1 - l0));
    const long sr = std::lrint(r0 + frac * (r1 - r0));
    out[i * 2 + 0] = static_cast<int16_t>(std::clamp<long>(sl, -32768L, 32767L));
    out[i * 2 + 1] = static_cast<int16_t>(std::clamp<long>(sr, -32768L, 32767L));
    pos += ratio;
  }
}

}  // namespace

bool parse_wav_from_file(std::FILE* fp, uint64_t riff_offset, uint32_t riff_size,
                         ParsedWavInfo& out) {
  if (!fp || riff_size < 12) {
    return false;
  }
  if (seek_u64(fp, riff_offset) != 0) {
    return false;
  }
  uint8_t riff_hdr[12]{};
  if (std::fread(riff_hdr, 1, 12, fp) != 12) {
    return false;
  }
  if (std::memcmp(riff_hdr, "RIFF", 4) != 0 || std::memcmp(riff_hdr + 8, "WAVE", 4) != 0) {
    return false;
  }

  const uint32_t declared_riff_end = read_u32_le(riff_hdr + 4) + 8;
  const uint64_t max_end =
      riff_offset + std::min<uint64_t>(riff_size, declared_riff_end);

  bool got_fmt = false;
  bool got_data = false;
  uint64_t cursor = riff_offset + 12;

  while (cursor + 8 <= max_end) {
    if (seek_u64(fp, cursor) != 0) {
      return false;
    }
    uint8_t ch_hdr[8]{};
    if (std::fread(ch_hdr, 1, 8, fp) != 8) {
      break;
    }
    const uint32_t ch_size = read_u32_le(ch_hdr + 4);
    const uint64_t payload_pos = cursor + 8;
    const uint64_t padded_size = static_cast<uint64_t>(ch_size) + (ch_size & 1u);

    if (payload_pos + ch_size > max_end) {
      break;
    }

    if (std::memcmp(ch_hdr, "fmt ", 4) == 0) {
      std::vector<uint8_t> fmt_buf(ch_size);
      if (ch_size > 0 && std::fread(fmt_buf.data(), 1, ch_size, fp) != ch_size) {
        return false;
      }
      if (!parse_fmt_chunk(fmt_buf.data(), ch_size, out)) {
        return false;
      }
      got_fmt = true;
    } else if (std::memcmp(ch_hdr, "data", 4) == 0) {
      out.data_offset = payload_pos;
      out.data_size = ch_size;
      got_data = true;
    }

    if (got_fmt && got_data) {
      return true;
    }
    cursor = payload_pos + padded_size;
  }

  return got_fmt && got_data;
}

bool parse_wav_from_memory(std::span<const uint8_t> riff_bytes, ParsedWavInfo& out) {
  if (riff_bytes.size() < 12) {
    return false;
  }
  if (std::memcmp(riff_bytes.data(), "RIFF", 4) != 0 ||
      std::memcmp(riff_bytes.data() + 8, "WAVE", 4) != 0) {
    return false;
  }

  const uint32_t declared_end = read_u32_le(riff_bytes.data() + 4) + 8;
  const size_t max_end = std::min<size_t>(riff_bytes.size(), declared_end);

  bool got_fmt = false;
  bool got_data = false;
  size_t cursor = 12;

  while (cursor + 8 <= max_end) {
    const uint8_t* ch_hdr = riff_bytes.data() + cursor;
    const uint32_t ch_size = read_u32_le(ch_hdr + 4);
    const size_t payload_pos = cursor + 8;
    const size_t padded_size = static_cast<size_t>(ch_size) + (ch_size & 1u);
    if (payload_pos + ch_size > max_end) {
      break;
    }

    if (std::memcmp(ch_hdr, "fmt ", 4) == 0) {
      if (!parse_fmt_chunk(riff_bytes.data() + payload_pos, ch_size, out)) {
        return false;
      }
      got_fmt = true;
    } else if (std::memcmp(ch_hdr, "data", 4) == 0) {
      out.data_offset = payload_pos;
      out.data_size = ch_size;
      got_data = true;
    }

    if (got_fmt && got_data) {
      return true;
    }
    cursor = payload_pos + padded_size;
  }

  return got_fmt && got_data;
}

void convert_frames_to_stereo_s16(const ParsedWavInfo& info, const uint8_t* src_bytes,
                                  size_t frame_count, std::vector<int16_t>& out_stereo_s16) {
  out_stereo_s16.resize(frame_count * 2);
  if (frame_count == 0 || info.block_align == 0 || info.channels == 0) {
    return;
  }

  const uint16_t bps_bytes = static_cast<uint16_t>(info.bits_per_sample / 8);

  // Fast path: already 16-bit stereo little-endian PCM
  if (info.subformat_tag == 0x0001 && info.bits_per_sample == 16 && info.channels == 2 &&
      info.block_align == 4) {
    for (size_t i = 0; i < frame_count * 2; ++i) {
      out_stereo_s16[i] = static_cast<int16_t>(read_u16_le(src_bytes + i * 2));
    }
    return;
  }

  for (size_t i = 0; i < frame_count; ++i) {
    const uint8_t* frame_ptr = src_bytes + i * info.block_align;
    const int16_t left = decode_sample_to_s16(frame_ptr, info.subformat_tag, info.bits_per_sample);
    const int16_t right = (info.channels >= 2)
                              ? decode_sample_to_s16(frame_ptr + bps_bytes, info.subformat_tag,
                                                     info.bits_per_sample)
                              : left;
    out_stereo_s16[i * 2 + 0] = left;
    out_stereo_s16[i * 2 + 1] = right;
  }
}

bool decode_wav_to_stereo_s16(std::span<const uint8_t> riff_bytes, int32_t target_sample_rate,
                              std::vector<int16_t>& out_stereo_s16) {
  ParsedWavInfo info{};
  if (!parse_wav_from_memory(riff_bytes, info)) {
    return false;
  }
  if (info.block_align == 0 || info.data_offset + info.data_size > riff_bytes.size()) {
    return false;
  }
  const size_t frame_count = info.data_size / info.block_align;
  std::vector<int16_t> native_stereo;
  convert_frames_to_stereo_s16(info, riff_bytes.data() + info.data_offset, frame_count,
                               native_stereo);
  resample_stereo_linear(native_stereo.data(), frame_count, info.sample_rate,
                         target_sample_rate, out_stereo_s16);
  return true;
}

bool load_wav_ref_to_stereo_s16(const WavStreamRef& ref, int32_t target_sample_rate,
                                std::vector<int16_t>& out_stereo_s16) {
  if (ref.file_path.empty() || ref.byte_size < 12) {
    return false;
  }
  std::FILE* fp = std::fopen(ref.file_path.c_str(), "rb");
  if (!fp) {
    return false;
  }
  if (seek_u64(fp, ref.byte_offset) != 0) {
    std::fclose(fp);
    return false;
  }
  std::vector<uint8_t> buf(ref.byte_size);
  const size_t got = std::fread(buf.data(), 1, buf.size(), fp);
  std::fclose(fp);
  if (got < 12) {
    return false;
  }
  buf.resize(got);
  return decode_wav_to_stereo_s16(buf, target_sample_rate, out_stereo_s16);
}

}  // namespace fm2k::audio
