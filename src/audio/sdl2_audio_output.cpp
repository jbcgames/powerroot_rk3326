#include "sdl2_audio_output.hpp"

#include <SDL.h>

#include <cstring>

namespace fm2k::audio {

Sdl2AudioOutput::~Sdl2AudioOutput() {
  stop();
}

void Sdl2AudioOutput::sdl_audio_callback(void* userdata, uint8_t* stream, int len) {
  if (!stream || len <= 0) {
    return;
  }
  auto* self = static_cast<Sdl2AudioOutput*>(userdata);
  const size_t frames = static_cast<size_t>(len) / (2 * sizeof(int16_t));
  if (!self || !self->mixer_ || frames == 0) {
    std::memset(stream, 0, static_cast<size_t>(len));
    return;
  }
  self->mixer_->mix_s16(reinterpret_cast<int16_t*>(stream), frames);
}

bool Sdl2AudioOutput::start(IAudioMixer& mixer, const AudioConfig& desired,
                            uint16_t buffer_frames) {
  stop();
  if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0) {
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
      return false;
    }
  }

  SDL_AudioSpec want{};
  want.freq = desired.sample_rate > 0 ? desired.sample_rate : 44100;
  want.format = AUDIO_S16SYS;
  want.channels = 2;
  want.samples = buffer_frames > 0 ? buffer_frames : 1024;
  want.callback = &Sdl2AudioOutput::sdl_audio_callback;
  want.userdata = this;

  SDL_AudioSpec have{};
  const SDL_AudioDeviceID dev =
      SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
  if (dev == 0) {
    return false;
  }

  mixer_ = &mixer;
  device_id_ = static_cast<uint32_t>(dev);
  obtained_rate_ = have.freq;
  SDL_PauseAudioDevice(dev, 0);
  return true;
}

void Sdl2AudioOutput::stop() {
  if (device_id_ != 0) {
    const SDL_AudioDeviceID dev = static_cast<SDL_AudioDeviceID>(device_id_);
    SDL_LockAudioDevice(dev);
    mixer_ = nullptr;
    SDL_UnlockAudioDevice(dev);
    SDL_CloseAudioDevice(dev);
    device_id_ = 0;
    obtained_rate_ = 0;
  }
}

}  // namespace fm2k::audio
