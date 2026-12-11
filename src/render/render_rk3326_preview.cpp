#include <SDL.h>

#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "fm2k/core.hpp"
#include "fm2k/formats.hpp"
#include "fm2k/render.hpp"
#include "fm2k/vm.hpp"
#include "font_renderer.hpp"
#include "gles2_presenter.hpp"

#if defined(__linux__)
#include <unistd.h>
#endif

namespace {

volatile std::sig_atomic_t g_quit = 0;

void on_signal(int) {
  g_quit = 1;
}

std::string find_data_dir(const char* cli_dir) {
  namespace fs = std::filesystem;
  if (cli_dir && fs::is_directory(cli_dir)) {
    return cli_dir;
  }
  if (const char* env = std::getenv("FM2K_SAMPLE_DIR")) {
    if (fs::is_directory(env)) {
      return env;
    }
  }
  const char* candidates[] = {
      "/roms/ports/powerroot3/data",
      "data",
      "../Sample Game",
      "../../Sample Game",
      "/mnt/f/Laptop/Port/2d fighter maker 2nd/Sample Game",
  };
  for (const char* c : candidates) {
    std::error_code ec;
    if (fs::is_directory(c, ec)) {
      return c;
    }
  }
  return {};
}

std::string find_font_path(const char* cli_font) {
  namespace fs = std::filesystem;
  if (cli_font && fs::is_regular_file(cli_font)) {
    return cli_font;
  }
  const char* candidates[] = {
      "/roms/ports/powerroot3/BIZUDGothic-Regular.ttf",
      "BIZUDGothic-Regular.ttf",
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
  return {};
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

int32_t find_first_i_step(const fm2k::CommonBank& bank, uint16_t skill_idx) {
  if (static_cast<size_t>(skill_idx + 1) >= bank.skills.size()) {
    return -1;
  }
  const uint16_t sb = bank.skills[skill_idx].start_block;
  const uint16_t eb = bank.skills[skill_idx + 1].start_block;
  for (uint16_t s = sb; s < eb && s < bank.blocks.size(); ++s) {
    if (bank.blocks[s].opcode() == fm2k::Opcode::I) {
      // RenderObject reads step - 1 (post-[I] step)
      return static_cast<int32_t>(s) + 1;
    }
  }
  return -1;
}

std::vector<int32_t> collect_i_steps(const fm2k::CommonBank& bank, uint16_t skill_idx) {
  std::vector<int32_t> steps;
  if (static_cast<size_t>(skill_idx + 1) >= bank.skills.size()) {
    return steps;
  }
  const uint16_t sb = bank.skills[skill_idx].start_block;
  const uint16_t eb = bank.skills[skill_idx + 1].start_block;
  for (uint16_t s = sb; s < eb && s < bank.blocks.size(); ++s) {
    if (bank.blocks[s].opcode() == fm2k::Opcode::I) {
      steps.push_back(static_cast<int32_t>(s) + 1);
    }
  }
  return steps;
}

}  // namespace

int main(int argc, char** argv) {
  const char* cli_data = nullptr;
  const char* cli_font = nullptr;
  double max_seconds = 0.0;
  uint64_t max_frames = 0;

  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--data") == 0 && i + 1 < argc) {
      cli_data = argv[++i];
    } else if (std::strcmp(argv[i], "--font") == 0 && i + 1 < argc) {
      cli_font = argv[++i];
    } else if (std::strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
      max_seconds = std::strtod(argv[++i], nullptr);
    } else if (std::strcmp(argv[i], "--max-frames") == 0 && i + 1 < argc) {
      max_frames = static_cast<uint64_t>(std::strtoull(argv[++i], nullptr, 10));
    }
  }

  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);

  const std::string data_dir = find_data_dir(cli_data);
  if (data_dir.empty()) {
    std::fprintf(stderr, "ERROR: Sample Game data directory not found.\n");
    return 1;
  }

  fm2k::PathResolver resolver(data_dir);
  const auto kgt_path = resolver.resolve("Power Root 3-0.KGT");
  const auto stg_path = resolver.resolve_asset("Canterlot_Garden", ".stage");
  const auto p1_path = resolver.resolve_asset("Applejack", ".player");
  const auto p2_path = resolver.resolve_asset("Twilight_Sparkle", ".player");
  if (!kgt_path || !stg_path || !p1_path || !p2_path) {
    std::fprintf(stderr, "ERROR: Missing required Sample Game assets in %s\n", data_dir.c_str());
    return 1;
  }

  const auto kgt = fm2k::AssetLoader::load_kgt(*kgt_path);
  const auto stg = fm2k::AssetLoader::load_stage(*stg_path);
  const auto p1 = fm2k::AssetLoader::load_player(*p1_path);
  const auto p2 = fm2k::AssetLoader::load_player(*p2_path);
  if (!kgt || !stg || !p1 || !p2) {
    std::fprintf(stderr, "ERROR: Failed to parse Sample Game assets.\n");
    return 1;
  }

  fm2k::render::FontRenderer font;
  const std::string font_path = find_font_path(cli_font);
  if (!font_path.empty()) {
    font.load_ttf(font_path);
  }

  fm2k::render::Gles2Presenter presenter;
  if (!presenter.init("Power Root 3-0 - Canterlot Garden Preview", false)) {
    return 1;
  }
  std::printf("SDL Video Driver: %s\n", presenter.video_driver().c_str());
  std::printf("GL_RENDERER: %s\n", presenter.gl_renderer().c_str());
  std::printf("GL_VERSION: %s\n", presenter.gl_version().c_str());
  std::fflush(stdout);

  fm2k::MatchAssets assets{};
  assets.kgt = &*kgt;
  assets.stage = &*stg;
  assets.players[0] = &*p1;
  assets.players[1] = &*p2;

  fm2k::SimState state{};
  state.cam_x = 320;
  state.cam_y = 480;
  state.mode = fm2k::GameMode::VsSingle;
  state.screen_id = fm2k::ScreenId::VsMatch;

  // Player slots: Applejack (pal 6 = Horsies AB) vs Twilight Sparkle (pal 7 = Horsies BC)
  state.players[0].loaded = true;
  state.players[0].hp = 440;
  state.players[0].max_hp = 515;
  state.players[0].sp_sub = 80;
  state.players[0].sp_max_sub = 100;
  state.players[0].palette_idx = 6;

  state.players[1].loaded = true;
  state.players[1].hp = 360;
  state.players[1].max_hp = 495;
  state.players[1].sp_sub = 60;
  state.players[1].sp_max_sub = 100;
  state.players[1].palette_idx = 7;

  int32_t next_obj = 0;

  // Spawn Canterlot_Garden.stage layers
  for (size_t i = 1; i + 1 < stg->bank.skills.size(); ++i) {
    const int32_t i_step = find_first_i_step(stg->bank, static_cast<uint16_t>(i));
    if (i_step < 0) {
      continue;
    }
    const auto& blk = stg->bank.blocks[static_cast<size_t>(i_step - 1)];
    if ((blk.u16(3) & 0x1FFFu) >= stg->bank.images.size() ||
        stg->bank.images[blk.u16(3) & 0x1FFFu].width == 0) {
      continue;
    }
    auto& o = state.objects[next_obj++];
    o.type = fm2k::ObjectType::ScriptActor;
    o.actor_subtype = fm2k::ActorSubtype::Stage;
    o.priority = (stg->bank.skills[i].type == 3) ? 100 : 12;
    o.img_id = -1;
    o.action_id = static_cast<int32_t>(i);
    o.step = i_step;
    // Apply stage layer COLOR opcodes if present before [I]
    const uint16_t sb = stg->bank.skills[i].start_block;
    for (uint16_t s = sb; s < static_cast<uint16_t>(i_step - 1); ++s) {
      if (stg->bank.blocks[s].opcode() == fm2k::Opcode::COLOR) {
        const auto& cb = stg->bank.blocks[s];
        o.blend_mode = cb.u8(1);
        o.tint_rgba = {cb.i8(2), cb.i8(3), cb.i8(4), cb.i8(5)};
      }
    }
  }

  // Fighters
  const auto p1_idle = collect_i_steps(p1->bank, p1->builtin_skills.standing);
  const auto p2_idle = collect_i_steps(p2->bank, p2->builtin_skills.standing);

  const int32_t p1_obj_idx = next_obj++;
  {
    auto& o = state.objects[p1_obj_idx];
    o.type = fm2k::ObjectType::ScriptActor;
    o.actor_subtype = fm2k::ActorSubtype::Fighter;
    o.owner_slot_idx = 0;
    o.priority = 50;
    o.img_id = -1;
    o.obj_flags = 0x40000000u;
    o.x = fm2k::Fixed16_16::from_int(520);
    o.y = fm2k::Fixed16_16{fm2k::kFloorYNormal};
    o.facing = 0;
    o.action_id = p1->builtin_skills.standing;
    o.step = p1_idle.empty() ? 0 : p1_idle[0];
  }

  const int32_t p2_obj_idx = next_obj++;
  {
    auto& o = state.objects[p2_obj_idx];
    o.type = fm2k::ObjectType::ScriptActor;
    o.actor_subtype = fm2k::ActorSubtype::Fighter;
    o.owner_slot_idx = 1;
    o.priority = 50;
    o.img_id = -1;
    o.obj_flags = 0x40000000u;
    o.x = fm2k::Fixed16_16::from_int(760);
    o.y = fm2k::Fixed16_16{fm2k::kFloorYNormal};
    o.facing = 1;
    o.action_id = p2->builtin_skills.standing;
    o.step = p2_idle.empty() ? 0 : p2_idle[0];
  }

  // KGT Match HUD frames + HP bars + timer
  auto spawn_kgt = [&](uint16_t skill_id, int32_t x, int32_t y, int32_t tag, int32_t pri) {
    const int32_t st = find_first_i_step(kgt->bank, skill_id);
    if (st < 0 || next_obj >= fm2k::kMaxObjects) return;
    auto& o = state.objects[next_obj++];
    o.type = fm2k::ObjectType::ScriptActor;
    o.actor_subtype = fm2k::ActorSubtype::KgtHud;
    o.priority = pri;
    o.img_id = -1;
    o.x = fm2k::Fixed16_16::from_int(x);
    o.y = fm2k::Fixed16_16::from_int(y);
    o.action_id = skill_id;
    o.step = st;
    o.generic_state = tag;
  };
  spawn_kgt(57, 0, 0, 0, 101);    // Top HUD frame
  spawn_kgt(58, 0, 0, 0, 101);    // P1 SP frame
  spawn_kgt(59, 0, 0, 0, 101);    // P2 SP frame
  spawn_kgt(64, 0, 0, 0, 101);    // Center badge
  spawn_kgt(67, 0, 0, 10, 102);   // P1 HP bar
  spawn_kgt(68, 0, 0, 11, 102);   // P2 HP bar
  spawn_kgt(55, 43, 90, 0, 102);  // P1 Win mark ON
  spawn_kgt(56, 581, 90, 0, 102); // P2 Win mark OFF
  spawn_kgt(44, 301, 16, 0, 102); // Timer '9'
  spawn_kgt(44, 323, 16, 0, 102); // Timer '9'

  fm2k::SpriteCache cache(96u * 1024u * 1024u);
  fm2k::SoftwareRenderer555 renderer;
  fm2k::Framebuffer555 fb;

  const auto start_tp = std::chrono::steady_clock::now();
  auto fps_tp = start_tp;
  uint64_t fps_frames = 0;
  double measured_fps = 60.0;
  double total_render_ms = 0.0;
  double total_font_ms = 0.0;
  double total_present_ms = 0.0;
  uint64_t frame_idx = 0;

  while (!g_quit && presenter.poll_events()) {
    if (!p1_idle.empty()) {
      state.objects[p1_obj_idx].step = p1_idle[(frame_idx / 4) % p1_idle.size()];
    }
    if (!p2_idle.empty()) {
      state.objects[p2_obj_idx].step = p2_idle[(frame_idx / 4) % p2_idle.size()];
    }
    // Gentle camera sway across Canterlot Garden
    const int32_t sway = static_cast<int32_t>((frame_idx % 240));
    state.cam_x = 260 + (sway < 120 ? sway : 240 - sway) / 2;

    const auto t0 = std::chrono::steady_clock::now();
    renderer.render_frame(state, assets, cache, fb);
    const auto t1 = std::chrono::steady_clock::now();

    if (font.is_loaded()) {
      char hud_line[128];
      std::snprintf(hud_line, sizeof(hud_line),
                    "CANTERLOT GARDEN | AJ(P6) vs TS(P7) | %.1f FPS", measured_fps);
      font.draw_text_utf8(fb, 14, 454, hud_line, 14, fm2k::pack_rgb555(31, 31, 31), true);
    }
    const auto t2 = std::chrono::steady_clock::now();

    presenter.present(fb);
    const auto t3 = std::chrono::steady_clock::now();

    total_render_ms += std::chrono::duration<double, std::milli>(t1 - t0).count();
    total_font_ms += std::chrono::duration<double, std::milli>(t2 - t1).count();
    total_present_ms += std::chrono::duration<double, std::milli>(t3 - t2).count();
    ++frame_idx;
    ++fps_frames;

    const auto now = std::chrono::steady_clock::now();
    const double fps_elapsed = std::chrono::duration<double>(now - fps_tp).count();
    if (fps_elapsed >= 0.5) {
      measured_fps = static_cast<double>(fps_frames) / fps_elapsed;
      fps_frames = 0;
      fps_tp = now;
    }

    if (max_frames > 0 && frame_idx >= max_frames) {
      break;
    }
    if (max_seconds > 0.0 &&
        std::chrono::duration<double>(now - start_tp).count() >= max_seconds) {
      break;
    }
  }

  const double denom = frame_idx > 0 ? static_cast<double>(frame_idx) : 1.0;
  std::printf("PREVIEW SUMMARY: frames=%llu fps=%.2f avg_render=%.2fms avg_font=%.2fms avg_present=%.2fms cache_bytes=%zu rss_kib=%zu\n",
              static_cast<unsigned long long>(frame_idx), measured_fps,
              total_render_ms / denom, total_font_ms / denom, total_present_ms / denom,
              cache.bytes_used(), read_rss_kib());
  SDL_Quit();
  return 0;
}
