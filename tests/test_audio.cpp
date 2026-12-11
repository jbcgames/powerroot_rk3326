#include "audio_mixer.hpp"
#include "bgm_streamer.hpp"
#include "wav_decoder.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#define CHECK(cond)                                                               \
  do {                                                                            \
    if (!(cond)) {                                                                \
      std::fprintf(stderr, "CHECK FAILED (%s:%d): %s\n", __FILE__, __LINE__, #cond); \
      std::abort();                                                               \
    }                                                                             \
  } while (0)

#if defined(__linux__)
#include <unistd.h>
#endif

namespace {

void push_u16(std::vector<uint8_t>& v, uint16_t x) {
  v.push_back(static_cast<uint8_t>(x & 0xFF));
  v.push_back(static_cast<uint8_t>((x >> 8) & 0xFF));
}

void push_u32(std::vector<uint8_t>& v, uint32_t x) {
  v.push_back(static_cast<uint8_t>(x & 0xFF));
  v.push_back(static_cast<uint8_t>((x >> 8) & 0xFF));
  v.push_back(static_cast<uint8_t>((x >> 16) & 0xFF));
  v.push_back(static_cast<uint8_t>((x >> 24) & 0xFF));
}

void push_str(std::vector<uint8_t>& v, const char* s) {
  v.insert(v.end(), s, s + 4);
}

std::vector<uint8_t> build_synthetic_wav(uint16_t format_tag, uint16_t subformat_tag,
                                         uint16_t channels, uint32_t sample_rate,
                                         uint16_t bits_per_sample,
                                         const std::vector<uint8_t>& pcm_data,
                                         bool add_junk_chunks) {
  std::vector<uint8_t> body;
  push_str(body, "WAVE");

  if (add_junk_chunks) {
    // Odd-sized JUNK chunk before 'fmt ' to test even-byte padding traversal
    push_str(body, "JUNK");
    push_u32(body, 5);
    body.insert(body.end(), {1, 2, 3, 4, 5, 0});
  }

  push_str(body, "fmt ");
  const uint32_t fmt_size = (format_tag == 0xFFFE) ? 40u : 16u;
  push_u32(body, fmt_size);
  const uint16_t block_align = static_cast<uint16_t>(channels * (bits_per_sample / 8));
  push_u16(body, format_tag);
  push_u16(body, channels);
  push_u32(body, sample_rate);
  push_u32(body, sample_rate * block_align);
  push_u16(body, block_align);
  push_u16(body, bits_per_sample);
  if (format_tag == 0xFFFE) {
    push_u16(body, 22);
    push_u16(body, bits_per_sample);
    push_u32(body, channels == 2 ? 3u : 4u);
    push_u16(body, subformat_tag);
    // Remaining 14 bytes of KSDATAFORMAT_SUBTYPE_PCM GUID
    for (int i = 0; i < 14; ++i) {
      body.push_back(static_cast<uint8_t>(i));
    }
  }

  push_str(body, "data");
  push_u32(body, static_cast<uint32_t>(pcm_data.size()));
  body.insert(body.end(), pcm_data.begin(), pcm_data.end());
  if (pcm_data.size() & 1u) {
    body.push_back(0);
  }

  if (add_junk_chunks) {
    push_str(body, "LIST");
    push_u32(body, 4);
    push_str(body, "INFO");
  }

  std::vector<uint8_t> riff;
  push_str(riff, "RIFF");
  push_u32(riff, static_cast<uint32_t>(body.size()));
  riff.insert(riff.end(), body.begin(), body.end());
  return riff;
}

int64_t peak_abs(const std::vector<int16_t>& buf) {
  int64_t peak = 0;
  for (int16_t s : buf) {
    const int64_t a = std::abs(static_cast<int64_t>(s));
    if (a > peak) peak = a;
  }
  return peak;
}

size_t get_rss_kib() {
#if defined(__linux__)
  std::ifstream f("/proc/self/statm");
  size_t vsize = 0, rss_pages = 0;
  if (f >> vsize >> rss_pages) {
    const long page_sz = sysconf(_SC_PAGESIZE);
    return (rss_pages * static_cast<size_t>(page_sz)) / 1024u;
  }
#endif
  return 0;
}

void test_synthetic_formats() {
  // 1. 8-bit unsigned mono @ 22050 Hz -> resampled to 44100 Hz stereo
  {
    std::vector<uint8_t> pcm8(2205, 192);  // +64 above 128 -> ~+16384
    auto wav = build_synthetic_wav(0x0001, 0x0001, 1, 22050, 8, pcm8, true);
    std::vector<int16_t> out;
    CHECK(fm2k::audio::decode_wav_to_stereo_s16(wav, 44100, out));
    CHECK(out.size() == 4410 * 2);
    CHECK(out[0] == 16384 && out[1] == 16384);
  }

  // 2. 24-bit signed stereo PCM @ 44100 Hz
  {
    std::vector<uint8_t> pcm24;
    for (int i = 0; i < 200; ++i) {
      // +0x400000 -> +16384, -0x400000 -> -16384
      pcm24.insert(pcm24.end(), {0x00, 0x00, 0x40, 0x00, 0x00, 0xC0});
    }
    auto wav = build_synthetic_wav(0x0001, 0x0001, 2, 44100, 24, pcm24, true);
    std::vector<int16_t> out;
    CHECK(fm2k::audio::decode_wav_to_stereo_s16(wav, 44100, out));
    CHECK(out.size() == 200 * 2);
    CHECK(out[0] == 16384 && out[1] == -16384);
  }

  // 3. WAVE_FORMAT_EXTENSIBLE (0xFFFE) 24-bit stereo @ 48000 Hz -> 44100 Hz
  {
    std::vector<uint8_t> pcm24;
    for (int i = 0; i < 480; ++i) {
      const float phase = static_cast<float>(i) * 0.1f;
      const int32_t s = static_cast<int32_t>(std::sin(phase) * 0x400000);
      for (int ch = 0; ch < 2; ++ch) {
        pcm24.push_back(static_cast<uint8_t>(s & 0xFF));
        pcm24.push_back(static_cast<uint8_t>((s >> 8) & 0xFF));
        pcm24.push_back(static_cast<uint8_t>((s >> 16) & 0xFF));
      }
    }
    auto wav = build_synthetic_wav(0xFFFE, 0x0001, 2, 48000, 24, pcm24, false);
    std::vector<int16_t> out;
    CHECK(fm2k::audio::decode_wav_to_stereo_s16(wav, 44100, out));
    CHECK(out.size() == 441 * 2);
    CHECK(peak_abs(out) > 10000);
  }

  // 4. WAVE_FORMAT_IEEE_FLOAT (0x0003) 32-bit float stereo @ 44100 Hz + clamping
  {
    std::vector<uint8_t> pcm_f;
    const float samples[4] = {0.5f, -0.5f, 2.0f, -2.0f};
    for (float s : samples) {
      uint8_t b[4]{};
      std::memcpy(b, &s, 4);
      pcm_f.insert(pcm_f.end(), b, b + 4);
    }
    auto wav = build_synthetic_wav(0x0003, 0x0003, 2, 44100, 32, pcm_f, true);
    std::vector<int16_t> out;
    CHECK(fm2k::audio::decode_wav_to_stereo_s16(wav, 44100, out));
    CHECK(out.size() == 4);
    CHECK(std::abs(out[0] - 16384) <= 1);
    CHECK(std::abs(out[1] + 16384) <= 1);
    CHECK(out[2] == 32767);
    CHECK(out[3] == -32767);
  }
}

void test_polyphony_and_streaming_loop() {
  fm2k::AudioConfig cfg{};
  cfg.sample_rate = 44100;
  cfg.channels = 2;
  cfg.max_sfx_voices = 16;
  fm2k::audio::SoftwareAudioMixer mixer(cfg);

  // Trigger 20 voices (max 16 -> oldest 4 evicted) and verify saturation clamp
  auto clip = std::make_shared<std::vector<int16_t>>(512 * 2, 5000);
  for (uint32_t i = 0; i < 20; ++i) {
    mixer.play_pcm_sfx(clip, i);
  }
  CHECK(mixer.active_sfx_count() == 16);

  std::vector<int16_t> out(256 * 2, 0);
  mixer.mix_s16(out.data(), 256);
  CHECK(out[0] == 32767 && out[1] == 32767);

  // Finish remaining 256 frames -> all voices clear
  mixer.mix_s16(out.data(), 256);
  CHECK(mixer.active_sfx_count() == 0);

  // Write a >70 KiB embedded WAV inside a temp file to exercise chunk refills + looping
  const std::filesystem::path tmp_path =
      std::filesystem::temp_directory_path() / "fm2k_test_stream.bin";
  {
    std::vector<uint8_t> pcm16(20000 * 4);  // 80,000 B (> 65,536 B chunk buffer)
    for (size_t i = 0; i < 20000; ++i) {
      const int16_t v = static_cast<int16_t>((i % 200 < 100) ? 4000 : -4000);
      pcm16[i * 4 + 0] = static_cast<uint8_t>(v & 0xFF);
      pcm16[i * 4 + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
      pcm16[i * 4 + 2] = static_cast<uint8_t>(v & 0xFF);
      pcm16[i * 4 + 3] = static_cast<uint8_t>((v >> 8) & 0xFF);
    }
    auto wav = build_synthetic_wav(0x0001, 0x0001, 2, 44100, 16, pcm16, false);
    std::ofstream ofs(tmp_path, std::ios::binary);
    // Prepend 123 dummy header bytes to test non-zero file offset
    std::vector<uint8_t> prefix(123, 0xAA);
    ofs.write(reinterpret_cast<const char*>(prefix.data()), static_cast<std::streamsize>(prefix.size()));
    ofs.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));

    fm2k::WavStreamRef bgm_ref{};
    bgm_ref.file_path = tmp_path.string();
    bgm_ref.byte_offset = 123;
    bgm_ref.byte_size = static_cast<uint32_t>(wav.size());
    bgm_ref.loop_flag = true;

    mixer.play_bgm(bgm_ref);
    CHECK(mixer.is_bgm_active());

    // Mix 30,000 frames (> 20,000 length -> proves seamless loop across wrap!)
    std::vector<int16_t> mix_buf(10000 * 2);
    for (int iter = 0; iter < 3; ++iter) {
      mixer.mix_s16(mix_buf.data(), 10000);
      CHECK(peak_abs(mix_buf) == 4000);
      CHECK(mixer.is_bgm_active());
    }

    // Now test non-looping stop at EOF
    bgm_ref.loop_flag = false;
    mixer.play_bgm(bgm_ref);
    mixer.mix_s16(mix_buf.data(), 10000);
    CHECK(mixer.is_bgm_active());
    mixer.mix_s16(mix_buf.data(), 10000);
    // On exact boundary, next pull or end marks inactive
    mixer.mix_s16(mix_buf.data(), 1024);
    CHECK(!mixer.is_bgm_active());
    mixer.stop_all();
  }
  std::error_code ec;
  std::filesystem::remove(tmp_path, ec);
}

std::string find_sample_game_dir() {
  if (const char* env = std::getenv("FM2K_SAMPLE_GAME_DIR")) {
    if (std::filesystem::exists(env)) {
      return env;
    }
  }
  const char* candidates[] = {
      "Sample Game",
      "../Sample Game",
      "../../Sample Game",
      "/mnt/f/Laptop/Port/2d fighter maker 2nd/Sample Game",
      "/roms/ports/powerroot3/data",
  };
  for (const char* c : candidates) {
    if (std::filesystem::exists(std::filesystem::path(c) / "Forest.stage")) {
      return c;
    }
  }
  return {};
}

void test_real_sample_game_assets() {
  const std::string dir = find_sample_game_dir();
  if (dir.empty()) {
    std::printf("[SKIP] Sample Game directory not found; real-asset streaming tests skipped.\n");
    return;
  }
  std::printf("[INFO] Testing real Sample Game WAVs in: %s\n", dir.c_str());

  fm2k::AudioConfig cfg{};
  cfg.sample_rate = 44100;
  cfg.channels = 2;
  cfg.max_sfx_voices = 16;
  fm2k::audio::SoftwareAudioMixer mixer(cfg);

  const size_t rss_before = get_rss_kib();

  // 1. Forest.stage: 150.6 MB file, 24-bit 44.1 kHz Rain.wav (75.4 MB) at offset 1594785
  {
    fm2k::WavStreamRef ref{};
    ref.file_path = (std::filesystem::path(dir) / "Forest.stage").string();
    ref.byte_offset = 1594785;
    ref.byte_size = 75412958;
    ref.loop_flag = true;
    mixer.play_bgm(ref);
    CHECK(mixer.is_bgm_active());

    std::vector<int16_t> pcm(44100 * 2);
    // Stream 2 seconds (including chunk boundary crossing)
    mixer.mix_s16(pcm.data(), 44100);
    mixer.mix_s16(pcm.data(), 44100);
    const int64_t pk = peak_abs(pcm);
    std::printf("  Forest.stage 24-bit Rain.wav peak=%lld\n", static_cast<long long>(pk));
    CHECK(pk > 0);
  }

  // 2. Canterlot_Garden.stage: 16-bit 44.1 kHz BGM (69.1 MB) at offset 5863053
  {
    fm2k::WavStreamRef ref{};
    ref.file_path = (std::filesystem::path(dir) / "Canterlot_Garden.stage").string();
    ref.byte_offset = 5863053;
    ref.byte_size = 69088012;
    ref.loop_flag = true;
    mixer.play_bgm(ref);
    CHECK(mixer.is_bgm_active());

    std::vector<int16_t> pcm(22050 * 2);
    mixer.mix_s16(pcm.data(), 22050);
    const int64_t pk = peak_abs(pcm);
    std::printf("  Canterlot_Garden.stage 16-bit BGM peak=%lld\n", static_cast<long long>(pk));
    CHECK(pk > 0);
  }

  mixer.stop_bgm();

  // 3. Fluttershy.player: 0xFFFE 24-bit 48kHz @ 2950888 & 0x0003 32-bit float @ 3112970
  {
    fm2k::WavStreamRef sfx_ext{};
    sfx_ext.file_path = (std::filesystem::path(dir) / "Fluttershy.player").string();
    sfx_ext.byte_offset = 2950888;
    sfx_ext.byte_size = 131396;
    mixer.play_sfx(sfx_ext, 1);
    CHECK(mixer.active_sfx_count() == 1);

    fm2k::WavStreamRef sfx_flt{};
    sfx_flt.file_path = (std::filesystem::path(dir) / "Fluttershy.player").string();
    sfx_flt.byte_offset = 3112970;
    sfx_flt.byte_size = 853240;
    mixer.play_sfx(sfx_flt, 2);
    CHECK(mixer.active_sfx_count() == 2);

    std::vector<int16_t> pcm(16384 * 2);
    mixer.mix_s16(pcm.data(), 16384);
    const int64_t pk = peak_abs(pcm);
    std::printf("  Fluttershy.player 0xFFFE+0x0003 mix peak=%lld\n", static_cast<long long>(pk));
    CHECK(pk > 0);
  }

  // 4. Power Root 3-0.KGT: WAV with leading 'bext' chunk before 'fmt ' @ 13208267
  {
    fm2k::WavStreamRef kgt_sfx{};
    kgt_sfx.file_path = (std::filesystem::path(dir) / "Power Root 3-0.KGT").string();
    kgt_sfx.byte_offset = 13208267;
    kgt_sfx.byte_size = 174412;
    mixer.play_sfx(kgt_sfx, 3);
    std::vector<int16_t> pcm(8192 * 2);
    mixer.mix_s16(pcm.data(), 8192);
    const int64_t pk = peak_abs(pcm);
    std::printf("  Power Root 3-0.KGT bext-prefixed WAV peak=%lld\n", static_cast<long long>(pk));
    CHECK(pk > 0);
  }

  const size_t rss_after = get_rss_kib();
  if (rss_before > 0 && rss_after > 0) {
    const long delta = static_cast<long>(rss_after) - static_cast<long>(rss_before);
    std::printf("  RSS before=%zu KiB after=%zu KiB delta=%+ld KiB\n", rss_before, rss_after, delta);
    // 144 MB of stage BGMs streamed with tiny RAM footprint (< 8 MiB delta including SFX cache)
    CHECK(delta < 8192);
  }
}

}  // namespace

int main() {
  test_synthetic_formats();
  test_polyphony_and_streaming_loop();
  test_real_sample_game_assets();
  std::printf("ALL fm2k_audio tests PASSED!\n");
  return 0;
}
