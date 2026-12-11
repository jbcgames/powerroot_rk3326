#include <SDL.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "audio_mixer.hpp"
#include "fm2k/audio.hpp"
#include "fm2k/input.hpp"
#include "fm2k/render.hpp"
#include "fm2k/types.hpp"
#include "font_renderer.hpp"
#include "game_session.hpp"
#include "gles2_presenter.hpp"
#include "sdl2_audio_output.hpp"

#if defined(__unix__)
#include <unistd.h>
#endif

namespace {

volatile std::sig_atomic_t g_quit = 0;

void on_signal(int) {
  g_quit = 1;
}

struct ScriptedKeyEvent {
  uint64_t start_frame = 0;
  uint64_t end_frame = 0;
  uint32_t mask = 0;
};

bool parse_script_keys(std::string_view spec, std::vector<ScriptedKeyEvent>& out) {
  out.clear();
  size_t pos = 0;
  while (pos < spec.size()) {
    const size_t comma = spec.find(',', pos);
    const std::string_view item =
        (comma == std::string_view::npos) ? spec.substr(pos) : spec.substr(pos, comma - pos);
    pos = (comma == std::string_view::npos) ? spec.size() : (comma + 1);
    if (item.empty()) {
      continue;
    }
    const size_t colon = item.find(':');
    if (colon == std::string_view::npos) {
      return false;
    }
    const std::string_view frame_part = item.substr(0, colon);
    const std::string mask_str(item.substr(colon + 1));
    uint64_t f0 = 0;
    uint64_t f1 = 0;
    const size_t dash = frame_part.find('-');
    if (dash == std::string_view::npos) {
      const std::string f_str(frame_part);
      f0 = std::strtoull(f_str.c_str(), nullptr, 10);
      f1 = f0;
    } else {
      const std::string s0(frame_part.substr(0, dash));
      const std::string s1(frame_part.substr(dash + 1));
      f0 = std::strtoull(s0.c_str(), nullptr, 10);
      f1 = std::strtoull(s1.c_str(), nullptr, 10);
    }
    const uint32_t mask = static_cast<uint32_t>(std::strtoul(mask_str.c_str(), nullptr, 0));
    out.push_back(ScriptedKeyEvent{f0, std::max(f0, f1), mask});
  }
  return true;
}

std::string resolve_data_dir(const std::string& cli_dir) {
  namespace fs = std::filesystem;
  if (!cli_dir.empty() && fs::is_directory(cli_dir)) {
    return cli_dir;
  }
  if (const char* env = std::getenv("FM2K_SAMPLE_DIR")) {
    if (fs::is_directory(env)) {
      return env;
    }
  }
  const char* candidates[] = {
      "data",
      "/roms/ports/powerroot3/data",
      "../Sample Game",
      "../../Sample Game",
      "Sample Game",
      "/mnt/f/Laptop/Port/2d fighter maker 2nd/Sample Game",
  };
  for (const char* c : candidates) {
    std::error_code ec;
    if (fs::is_directory(c, ec)) {
      return c;
    }
  }
  return cli_dir;
}

std::string resolve_font_path(const std::string& cli_font) {
  namespace fs = std::filesystem;
  if (!cli_font.empty() && fs::is_regular_file(cli_font)) {
    return cli_font;
  }
  const char* candidates[] = {
      "BIZUDGothic-Regular.ttf",
      "/roms/ports/powerroot3/BIZUDGothic-Regular.ttf",
      "third_party/fonts/BIZUDGothic-Regular.ttf",
      "../third_party/fonts/BIZUDGothic-Regular.ttf",
      "../../third_party/fonts/BIZUDGothic-Regular.ttf",
      "/mnt/f/Laptop/Port/2d fighter maker 2nd/port_rk3326/third_party/fonts/BIZUDGothic-Regular.ttf",
  };
  for (const char* c : candidates) {
    std::error_code ec;
    if (fs::is_regular_file(c, ec)) {
      return c;
    }
  }
  return cli_font;
}

size_t read_rss_kib() {
#if defined(__linux__)
  std::ifstream f("/proc/self/statm");
  size_t vsize = 0, rss_pages = 0;
  if (f >> vsize >> rss_pages) {
    const long pg = sysconf(_SC_PAGESIZE);
    return (rss_pages * static_cast<size_t>(pg)) / 1024u;
  }
#endif
  return 0;
}

size_t read_vmhwm_kib() {
#if defined(__linux__)
  std::ifstream f("/proc/self/status");
  std::string line;
  while (std::getline(f, line)) {
    if (line.rfind("VmHWM:", 0) == 0) {
      size_t val = 0;
      std::istringstream iss(line.substr(6));
      if (iss >> val) {
        return val;
      }
    }
  }
#endif
  return read_rss_kib();
}

struct InputDevices {
  std::vector<SDL_GameController*> controllers;
  std::vector<SDL_Joystick*> raw_joysticks;
  std::string primary_name = "keyboard";

  void refresh() {
    for (auto* c : controllers) {
      if (c) SDL_GameControllerClose(c);
    }
    controllers.clear();
    for (auto* j : raw_joysticks) {
      if (j) SDL_JoystickClose(j);
    }
    raw_joysticks.clear();
    primary_name = "keyboard";

    const int num_joy = SDL_NumJoysticks();
    for (int i = 0; i < num_joy; ++i) {
      if (SDL_IsGameController(i)) {
        if (SDL_GameController* gc = SDL_GameControllerOpen(i)) {
          if (controllers.empty()) {
            if (const char* n = SDL_GameControllerName(gc)) {
              primary_name = n;
            }
          }
          controllers.push_back(gc);
        }
      } else {
        if (SDL_Joystick* js = SDL_JoystickOpen(i)) {
          if (controllers.empty() && raw_joysticks.empty()) {
            if (const char* n = SDL_JoystickName(js)) {
              primary_name = n;
            }
          }
          raw_joysticks.push_back(js);
        }
      }
    }
  }

  void close_all() {
    for (auto* c : controllers) {
      if (c) SDL_GameControllerClose(c);
    }
    controllers.clear();
    for (auto* j : raw_joysticks) {
      if (j) SDL_JoystickClose(j);
    }
    raw_joysticks.clear();
  }
};

uint32_t sample_controller(SDL_GameController* gc, bool& out_quit_combo) {
  if (!gc) {
    return 0;
  }
  uint32_t mask = 0;
  if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) mask |= fm2k::kRawLeft;
  if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) mask |= fm2k::kRawRight;
  if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_UP)) mask |= fm2k::InputBit::Up;
  if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) mask |= fm2k::InputBit::Down;

  constexpr int16_t kDeadzone = 8000;
  const int16_t lx = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX);
  const int16_t ly = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY);
  if (lx < -kDeadzone) mask |= fm2k::kRawLeft;
  if (lx > kDeadzone) mask |= fm2k::kRawRight;
  if (ly < -kDeadzone) mask |= fm2k::InputBit::Up;
  if (ly > kDeadzone) mask |= fm2k::InputBit::Down;

  if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_A)) mask |= fm2k::InputBit::A;
  if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_B)) mask |= fm2k::InputBit::B;
  if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_X)) mask |= fm2k::InputBit::C;
  if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_Y)) mask |= fm2k::InputBit::D;
  if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) mask |= fm2k::InputBit::E;
  if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) mask |= fm2k::InputBit::F;

  const bool start = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_START) != 0;
  const bool back = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_BACK) != 0;
  if (start) {
    mask |= fm2k::InputBit::Pause;
  }
  if (start && back) {
    out_quit_combo = true;
  }
  return mask;
}

uint32_t sample_raw_joystick(SDL_Joystick* js, bool& out_quit_combo) {
  if (!js) {
    return 0;
  }
  uint32_t mask = 0;
  if (SDL_JoystickNumHats(js) > 0) {
    const uint8_t hat = SDL_JoystickGetHat(js, 0);
    if (hat & SDL_HAT_LEFT) mask |= fm2k::kRawLeft;
    if (hat & SDL_HAT_RIGHT) mask |= fm2k::kRawRight;
    if (hat & SDL_HAT_UP) mask |= fm2k::InputBit::Up;
    if (hat & SDL_HAT_DOWN) mask |= fm2k::InputBit::Down;
  }
  if (SDL_JoystickNumAxes(js) >= 2) {
    constexpr int16_t kDeadzone = 8000;
    const int16_t ax = SDL_JoystickGetAxis(js, 0);
    const int16_t ay = SDL_JoystickGetAxis(js, 1);
    if (ax < -kDeadzone) mask |= fm2k::kRawLeft;
    if (ax > kDeadzone) mask |= fm2k::kRawRight;
    if (ay < -kDeadzone) mask |= fm2k::InputBit::Up;
    if (ay > kDeadzone) mask |= fm2k::InputBit::Down;
  }
  // Fallback GO-Super Gamepad Linux raw button indices
  if (SDL_JoystickGetButton(js, 10)) mask |= fm2k::kRawLeft;
  if (SDL_JoystickGetButton(js, 11)) mask |= fm2k::kRawRight;
  if (SDL_JoystickGetButton(js, 8)) mask |= fm2k::InputBit::Up;
  if (SDL_JoystickGetButton(js, 9)) mask |= fm2k::InputBit::Down;
  if (SDL_JoystickGetButton(js, 1)) mask |= fm2k::InputBit::A;
  if (SDL_JoystickGetButton(js, 0)) mask |= fm2k::InputBit::B;
  if (SDL_JoystickGetButton(js, 2)) mask |= fm2k::InputBit::C;
  if (SDL_JoystickGetButton(js, 3)) mask |= fm2k::InputBit::D;
  if (SDL_JoystickGetButton(js, 4)) mask |= fm2k::InputBit::E;
  if (SDL_JoystickGetButton(js, 5)) mask |= fm2k::InputBit::F;
  const bool start = SDL_JoystickGetButton(js, 13) != 0;
  const bool back = SDL_JoystickGetButton(js, 12) != 0;
  if (start) mask |= fm2k::InputBit::Pause;
  if (start && back) out_quit_combo = true;
  return mask;
}

void sample_keyboard(uint32_t& p1_mask, uint32_t& p2_mask) {
  int num_keys = 0;
  const uint8_t* keys = SDL_GetKeyboardState(&num_keys);
  if (!keys) {
    return;
  }
  auto held = [&](SDL_Scancode sc) {
    return static_cast<int>(sc) < num_keys && keys[sc] != 0;
  };

  if (held(SDL_SCANCODE_LEFT)) p1_mask |= fm2k::kRawLeft;
  if (held(SDL_SCANCODE_RIGHT)) p1_mask |= fm2k::kRawRight;
  if (held(SDL_SCANCODE_UP)) p1_mask |= fm2k::InputBit::Up;
  if (held(SDL_SCANCODE_DOWN)) p1_mask |= fm2k::InputBit::Down;
  if (held(SDL_SCANCODE_Z)) p1_mask |= fm2k::InputBit::A;
  if (held(SDL_SCANCODE_X)) p1_mask |= fm2k::InputBit::B;
  if (held(SDL_SCANCODE_C)) p1_mask |= fm2k::InputBit::C;
  if (held(SDL_SCANCODE_V)) p1_mask |= fm2k::InputBit::D;
  if (held(SDL_SCANCODE_B)) p1_mask |= fm2k::InputBit::E;
  if (held(SDL_SCANCODE_N)) p1_mask |= fm2k::InputBit::F;
  if (held(SDL_SCANCODE_RETURN)) p1_mask |= fm2k::InputBit::Pause;

  if (held(SDL_SCANCODE_A)) p2_mask |= fm2k::kRawLeft;
  if (held(SDL_SCANCODE_D)) p2_mask |= fm2k::kRawRight;
  if (held(SDL_SCANCODE_W)) p2_mask |= fm2k::InputBit::Up;
  if (held(SDL_SCANCODE_S)) p2_mask |= fm2k::InputBit::Down;
  if (held(SDL_SCANCODE_J)) p2_mask |= fm2k::InputBit::A;
  if (held(SDL_SCANCODE_K)) p2_mask |= fm2k::InputBit::B;
  if (held(SDL_SCANCODE_L)) p2_mask |= fm2k::InputBit::C;
  if (held(SDL_SCANCODE_U)) p2_mask |= fm2k::InputBit::D;
  if (held(SDL_SCANCODE_I)) p2_mask |= fm2k::InputBit::E;
  if (held(SDL_SCANCODE_O)) p2_mask |= fm2k::InputBit::F;
}

void print_usage(const char* argv0) {
  std::printf(
      "Usage: %s [options]\n"
      "  --data <dir>                              Game data directory\n"
      "  --font <ttf>                              TrueType font file\n"
      "  --quick-match <p1> <p2> <st> <pal1> <pal2> Jump straight into VS match\n"
      "  --cpu-vs-cpu                              Set both players to CPU AI\n"
      "  --show-fps                                Render FPS/RSS telemetry overlay\n"
      "  --exit-after <frames>                     Cleanly exit after N rendered frames\n"
      "  --script-keys <frame[-end]:mask,...>      Inject scripted P1 input bitmasks\n",
      argv0);
}

}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);

  fm2k::AppLaunchOptions opts;
  uint64_t exit_after_frames = 0;
  std::vector<ScriptedKeyEvent> script_keys;

  for (int i = 1; i < argc; ++i) {
    const std::string_view arg(argv[i]);
    if (arg == "--help" || arg == "-h") {
      print_usage(argv[0]);
      return 0;
    } else if (arg == "--data" && i + 1 < argc) {
      opts.data_dir = argv[++i];
    } else if (arg == "--font" && i + 1 < argc) {
      opts.font_path = argv[++i];
    } else if (arg == "--quick-match" && i + 5 < argc) {
      opts.quick_match = true;
      opts.p1_char = std::atoi(argv[++i]);
      opts.p2_char = std::atoi(argv[++i]);
      opts.stage_idx = std::atoi(argv[++i]);
      opts.p1_palette = std::atoi(argv[++i]);
      opts.p2_palette = std::atoi(argv[++i]);
    } else if (arg == "--cpu-vs-cpu") {
      opts.cpu_vs_cpu = true;
    } else if (arg == "--show-fps") {
      opts.show_fps = true;
    } else if (arg == "--exit-after" && i + 1 < argc) {
      exit_after_frames = std::strtoull(argv[++i], nullptr, 10);
    } else if (arg == "--script-keys" && i + 1 < argc) {
      if (!parse_script_keys(argv[++i], script_keys)) {
        std::fprintf(stderr, "Invalid --script-keys syntax: %s\n", argv[i]);
        return 1;
      }
    } else {
      std::fprintf(stderr, "Unknown or incomplete option: %s\n", argv[i]);
      print_usage(argv[0]);
      return 1;
    }
  }

  opts.data_dir = resolve_data_dir(opts.data_dir);
  opts.font_path = resolve_font_path(opts.font_path);
  if (opts.data_dir.empty()) {
    std::fprintf(stderr, "Data directory not found. Pass --data <dir>.\n");
    return 1;
  }

#if defined(FM2K_TARGET_RK3326)
#if defined(__unix__)
  if (access("/usr/lib/aarch64-linux-gnu/libEGL.so", F_OK) == 0) {
    setenv("SDL_VIDEO_EGL_DRIVER", "/usr/lib/aarch64-linux-gnu/libEGL.so", 0);
    setenv("SDL_VIDEO_GL_DRIVER", "/usr/lib/aarch64-linux-gnu/libGLESv2.so", 0);
  }
  setenv("SDL_VIDEODRIVER", "kmsdrm", 0);
#endif
  constexpr bool kFullscreen = true;
#else
  constexpr bool kFullscreen = false;
#endif

  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) {
    // Graceful audio fallback on headless hosts with no audio driver
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) {
      std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
      return 1;
    }
  }

  const char* db_paths[] = {
      "/opt/system/Tools/PortMaster/gamecontrollerdb.txt",
      "/opt/tools/PortMaster/gamecontrollerdb.txt",
      "/roms/ports/PortMaster/gamecontrollerdb.txt",
      "gamecontrollerdb.txt",
  };
  for (const char* db : db_paths) {
#if defined(__unix__)
    if (access(db, R_OK) == 0) {
      SDL_GameControllerAddMappingsFromFile(db);
      break;
    }
#else
    if (std::filesystem::is_regular_file(db)) {
      SDL_GameControllerAddMappingsFromFile(db);
      break;
    }
#endif
  }

  InputDevices input_devs;
  input_devs.refresh();
  std::printf("INPUT: primary=%s controllers=%zu raw_joys=%zu\n",
              input_devs.primary_name.c_str(),
              input_devs.controllers.size(),
              input_devs.raw_joysticks.size());

  fm2k::render::Gles2Presenter presenter;
  if (!presenter.init("Power Root 3-0", kFullscreen)) {
    std::fprintf(stderr, "Failed to initialize Gles2Presenter\n");
    input_devs.close_all();
    SDL_Quit();
    return 1;
  }
  std::printf("VIDEO: driver=%s renderer=%s version=%s\n",
              presenter.video_driver().c_str(),
              presenter.gl_renderer().c_str(),
              presenter.gl_version().c_str());

  fm2k::render::FontRenderer fps_font;
  if (opts.show_fps && !opts.font_path.empty()) {
    fps_font.load_ttf(opts.font_path);
  }

  fm2k::AudioConfig audio_cfg{};
  auto mixer = fm2k::audio::create_software_audio_mixer(audio_cfg);
  fm2k::audio::Sdl2AudioOutput audio_out;
  const bool audio_started = audio_out.start(*mixer, audio_cfg, 1024);
  if (audio_started) {
    std::printf("AUDIO: SDL2 initialized rate=%d driver=%s\n",
                audio_out.obtained_sample_rate(),
                SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "unknown");
  } else {
    std::printf("AUDIO: fallback silent mixer (%s)\n", SDL_GetError());
  }

  fm2k::GameSession session;
  if (!session.init(opts, mixer.get())) {
    std::fprintf(stderr, "GameSession::init failed for data_dir=%s\n", opts.data_dir.c_str());
    audio_out.stop();
    presenter.shutdown();
    input_devs.close_all();
    SDL_Quit();
    return 1;
  }

  fm2k::Framebuffer555 fb;
  constexpr double kStepSec = 0.01;  // 100 Hz simulation
  constexpr int kMaxTicksPerFrame = 9;
  using Clock = std::chrono::steady_clock;

  auto prev_tp = Clock::now();
  auto fps_tp = prev_tp;
  double accum = 0.0;
  uint64_t frame_idx = 0;
  uint64_t fps_frames = 0;
  double measured_fps = 60.0;
  double total_tick_render_ms = 0.0;
  double total_present_ms = 0.0;
  size_t peak_rss_kib = read_vmhwm_kib();

  bool running = true;
  while (running && !g_quit && !session.should_quit()) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
      if (ev.type == SDL_QUIT) {
        running = false;
      } else if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE) {
        running = false;
      } else if (ev.type == SDL_CONTROLLERDEVICEADDED ||
                 ev.type == SDL_CONTROLLERDEVICEREMOVED ||
                 ev.type == SDL_JOYDEVICEADDED ||
                 ev.type == SDL_JOYDEVICEREMOVED) {
        input_devs.refresh();
      }
    }
    if (!running) {
      break;
    }

    uint32_t p1_raw = 0;
    uint32_t p2_raw = 0;
    bool combo_quit = false;
    sample_keyboard(p1_raw, p2_raw);

    if (!input_devs.controllers.empty()) {
      p1_raw |= sample_controller(input_devs.controllers[0], combo_quit);
      if (input_devs.controllers.size() > 1) {
        p2_raw |= sample_controller(input_devs.controllers[1], combo_quit);
      }
    } else if (!input_devs.raw_joysticks.empty()) {
      p1_raw |= sample_raw_joystick(input_devs.raw_joysticks[0], combo_quit);
      if (input_devs.raw_joysticks.size() > 1) {
        p2_raw |= sample_raw_joystick(input_devs.raw_joysticks[1], combo_quit);
      }
    }
    if (combo_quit) {
      running = false;
      break;
    }

    for (const auto& sk : script_keys) {
      if (frame_idx >= sk.start_frame && frame_idx <= sk.end_frame) {
        p1_raw |= sk.mask;
      }
    }

    const auto now_tp = Clock::now();
    double dt = std::chrono::duration<double>(now_tp - prev_tp).count();
    prev_tp = now_tp;
    if (dt < 0.0) dt = 0.0;
    if (dt > 0.1) dt = 0.1;
    accum += dt;

    const auto t0 = Clock::now();
    int ticks = 0;
    while (accum >= kStepSec && ticks < kMaxTicksPerFrame) {
      session.step_tick(p1_raw, p2_raw);
      accum -= kStepSec;
      ++ticks;
      if (session.should_quit()) {
        break;
      }
    }
    if (ticks == kMaxTicksPerFrame && accum >= kStepSec) {
      accum = 0.0;
    }
    if (ticks == 0 && frame_idx == 0) {
      session.step_tick(p1_raw, p2_raw);
    }

    session.render(fb);
    if (opts.show_fps && fps_font.is_loaded()) {
      char overlay[160];
      const size_t rss_now = read_rss_kib();
      peak_rss_kib = std::max(peak_rss_kib, rss_now);
      std::snprintf(overlay, sizeof(overlay), "%.1f FPS | %zu MiB | %s",
                    measured_fps, rss_now / 1024u, session.status_line().c_str());
      fps_font.draw_text_utf8(fb, 12, 54, overlay, 12, fm2k::pack_rgb555(31, 31, 31), true);
    }
    const auto t1 = Clock::now();

    presenter.present(fb);
    const auto t2 = Clock::now();

    total_tick_render_ms += std::chrono::duration<double, std::milli>(t1 - t0).count();
    total_present_ms += std::chrono::duration<double, std::milli>(t2 - t1).count();
    ++frame_idx;
    ++fps_frames;

    if ((frame_idx & 31u) == 0u) {
      peak_rss_kib = std::max(peak_rss_kib, read_vmhwm_kib());
    }

    const double fps_elapsed = std::chrono::duration<double>(t2 - fps_tp).count();
    if (fps_elapsed >= 0.5) {
      measured_fps = static_cast<double>(fps_frames) / fps_elapsed;
      fps_frames = 0;
      fps_tp = t2;
    }

    if (exit_after_frames > 0 && frame_idx >= exit_after_frames) {
      break;
    }
  }

  peak_rss_kib = std::max(peak_rss_kib, read_vmhwm_kib());
  const size_t final_rss_kib = read_rss_kib();
  const double denom = frame_idx > 0 ? static_cast<double>(frame_idx) : 1.0;
  std::printf(
      "POWERROOT3 SUMMARY: frames=%llu fps=%.2f avg_tick_render=%.2fms avg_present=%.2fms "
      "rss_kib=%zu peak_rss_kib=%zu audio=%s gamepad=%s status=%s\n",
      static_cast<unsigned long long>(frame_idx),
      measured_fps,
      total_tick_render_ms / denom,
      total_present_ms / denom,
      final_rss_kib,
      peak_rss_kib,
      audio_started ? "ok" : "silent",
      input_devs.primary_name.c_str(),
      session.status_line().c_str());

  session.shutdown();
  audio_out.stop();
  presenter.shutdown();
  input_devs.close_all();
  SDL_Quit();
  return 0;
}
