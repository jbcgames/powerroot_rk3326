#pragma once

#include <cstdint>

#include "fm2k/audio.hpp"

namespace fm2k::audio {

/// Optional SDL2 audio output driver feeding an IAudioMixer via SDL_OpenAudioDevice.
/// Kept separate from fm2k_audio so headless simulation targets stay zero-SDL.
class Sdl2AudioOutput {
 public:
  Sdl2AudioOutput() = default;
  ~Sdl2AudioOutput();

  Sdl2AudioOutput(const Sdl2AudioOutput&) = delete;
  Sdl2AudioOutput& operator=(const Sdl2AudioOutput&) = delete;

  bool start(IAudioMixer& mixer, const AudioConfig& desired = {},
             uint16_t buffer_frames = 1024);
  void stop();

  bool is_running() const { return device_id_ != 0; }
  int32_t obtained_sample_rate() const { return obtained_rate_; }

 private:
  static void sdl_audio_callback(void* userdata, uint8_t* stream, int len);

  uint32_t device_id_ = 0;
  int32_t obtained_rate_ = 0;
  IAudioMixer* mixer_ = nullptr;
};

}  // namespace fm2k::audio
