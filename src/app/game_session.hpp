#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "fm2k/audio.hpp"
#include "fm2k/render.hpp"
#include "fm2k/types.hpp"

namespace fm2k {

struct AppLaunchOptions {
  std::string data_dir;
  std::string font_path;
  bool quick_match = false;
  int p1_char = 0;       // index into kgt.characters
  int p2_char = 1;
  int stage_idx = 0;
  int p1_palette = 0;    // 0..7 Horsies
  int p2_palette = 1;
  bool cpu_vs_cpu = false;
  bool show_fps = false;
};

class GameSession {
 public:
  GameSession();
  ~GameSession();

  GameSession(const GameSession&) = delete;
  GameSession& operator=(const GameSession&) = delete;

  bool init(const AppLaunchOptions& opts, IAudioMixer* audio = nullptr);
  void shutdown();

  void step_tick(uint32_t p1_raw_input, uint32_t p2_raw_input);  // 100 Hz logic tick
  void render(Framebuffer555& fb);

  bool should_quit() const;
  ScreenId current_screen() const;
  std::string status_line() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace fm2k
