#pragma once

#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>

#include "fm2k/formats.hpp"

namespace fm2k::audio {

/// Parsed PCM stream geometry derived from a RIFF/WAVE header.
struct ParsedWavInfo {
  WavFormatTag format_tag = WavFormatTag::Pcm;
  uint16_t subformat_tag = 1;  // 1 = PCM, 3 = IEEE float (relevant for 0xFFFE)
  uint16_t channels = 0;
  uint32_t sample_rate = 0;
  uint16_t bits_per_sample = 0;
  uint16_t block_align = 0;
  uint64_t data_offset = 0;    // Absolute file offset (or byte offset within span)
  uint32_t data_size = 0;
};

/// Parses a RIFF/WAVE header from an open FILE* at `riff_offset` (max `riff_size` bytes).
bool parse_wav_from_file(std::FILE* fp, uint64_t riff_offset, uint32_t riff_size,
                         ParsedWavInfo& out);

/// Parses a RIFF/WAVE header from an in-memory byte span.
bool parse_wav_from_memory(std::span<const uint8_t> riff_bytes, ParsedWavInfo& out);

/// Converts `frame_count` interleaved source frames into stereo S16 frames (`frame_count * 2`).
/// Shared by both one-shot SFX decoding and streaming BGM decoding.
void convert_frames_to_stereo_s16(const ParsedWavInfo& info, const uint8_t* src_bytes,
                                  size_t frame_count, std::vector<int16_t>& out_stereo_s16);

/// Decodes a complete in-memory RIFF/WAVE payload into stereo S16 at `target_sample_rate`.
bool decode_wav_to_stereo_s16(std::span<const uint8_t> riff_bytes, int32_t target_sample_rate,
                              std::vector<int16_t>& out_stereo_s16);

/// Loads and decodes a WAV sound effect referenced by `WavStreamRef` from disk.
bool load_wav_ref_to_stereo_s16(const WavStreamRef& ref, int32_t target_sample_rate,
                                std::vector<int16_t>& out_stereo_s16);

}  // namespace fm2k::audio
