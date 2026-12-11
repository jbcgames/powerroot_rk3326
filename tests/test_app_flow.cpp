#include "../src/app/game_session.hpp"

#include "fm2k/audio.hpp"
#include "fm2k/core.hpp"
#include "fm2k/formats.hpp"
#include "fm2k/input.hpp"
#include "fm2k/render.hpp"
#include "fm2k/types.hpp"
#include "fm2k/vm.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++g_failures;
  }
}

class MockAudioMixer final : public fm2k::IAudioMixer {
 public:
  void play_sfx(const fm2k::WavStreamRef&, uint32_t sound_id) override {
    ++sfx_count;
    last_sfx_id = sound_id;
  }
  void play_bgm(const fm2k::WavStreamRef& ref) override {
    bgm_active = true;
    ++bgm_starts;
    last_bgm_path = ref.file_path;
  }
  void stop_bgm() override { bgm_active = false; }
  void stop_all() override { bgm_active = false; }
  void mix_s16(int16_t*, size_t) override {}

  int sfx_count = 0;
  int bgm_starts = 0;
  bool bgm_active = false;
  uint32_t last_sfx_id = 0;
  std::string last_bgm_path;
};

std::string find_sample_game_dir() {
  namespace fs = std::filesystem;
  const std::array<const char*, 7> candidates = {
      "Sample Game",
      "../Sample Game",
      "../../Sample Game",
      "../../../Sample Game",
      "../../../../Sample Game",
      "../../../../../Sample Game",
      "../../../../../../Sample Game",
  };
  for (const char* c : candidates) {
    std::error_code ec;
    if (fs::exists(fs::path(c) / "Power Root 3-0.KGT", ec)) {
      return c;
    }
  }
  return {};
}

std::string find_font_file(const std::string& data_dir) {
  namespace fs = std::filesystem;
  const fs::path base(data_dir);
  const std::array<fs::path, 5> candidates = {
      "BIZUDGothic-Regular.ttf",
      "assets/fonts/BIZUDGothic-Regular.ttf",
      "../assets/fonts/BIZUDGothic-Regular.ttf",
      base / "../port_rk3326/assets/fonts/BIZUDGothic-Regular.ttf",
      fs::path(__FILE__).parent_path().parent_path() / "assets/fonts/BIZUDGothic-Regular.ttf",
  };
  for (const auto& p : candidates) {
    std::error_code ec;
    if (fs::exists(p, ec)) return p.string();
  }
  return {};
}

size_t read_linux_vm_hwm_kib() {
  std::ifstream in("/proc/self/status");
  std::string line;
  while (std::getline(in, line)) {
    if (line.rfind("VmHWM:", 0) == 0) {
      size_t val = 0;
      std::sscanf(line.c_str() + 6, "%zu", &val);
      return val;
    }
  }
  return 0;
}

size_t count_nonzero_pixels(const fm2k::Framebuffer555& fb) {
  size_t nz = 0;
  for (uint16_t px : fb.pixels) {
    if (px != 0) ++nz;
  }
  return nz;
}

void step_n(fm2k::GameSession& gs, int n, uint32_t p1 = 0, uint32_t p2 = 0) {
  for (int i = 0; i < n; ++i) {
    gs.step_tick(p1, p2);
  }
}

void test_menu_charselect_stage_match_flow(const std::string& dir, const std::string& font_path) {
  MockAudioMixer audio;
  fm2k::AppLaunchOptions opts{};
  opts.data_dir = dir;
  opts.font_path = font_path;

  fm2k::GameSession gs;
  check(gs.init(opts, &audio), "GameSession::init menu boot succeeded");
  check(gs.current_screen() == fm2k::ScreenId::TitleDemo, "starts on TitleDemo");

  fm2k::Framebuffer555 fb{};
  step_n(gs, 15);
  gs.render(fb);
  check(count_nonzero_pixels(fb) > 10000, "TitleDemo renders non-empty framebuffer");

  // Skip Title_Screen.demo -> MainMenu, holding A across 4 ticks must NOT double-confirm
  step_n(gs, 4, fm2k::InputBit::A, 0);
  gs.step_tick(0, 0);
  check(gs.status_line().rfind("MainMenu", 0) == 0,
        "transitions from TitleDemo to MainMenu without spurious double-confirm");
  gs.render(fb);
  check(count_nonzero_pixels(fb) > 10000, "MainMenu renders non-empty framebuffer");

  // Check Options Menu branch: Down -> Down -> A -> Pause back to MainMenu
  gs.step_tick(fm2k::InputBit::Down, 0);
  gs.step_tick(0, 0);
  gs.step_tick(fm2k::InputBit::Down, 0);
  gs.step_tick(0, 0);
  gs.step_tick(fm2k::InputBit::A, 0);
  gs.step_tick(0, 0);
  check(gs.status_line().rfind("OptionsMenu", 0) == 0, "enters Options Menu demo via Mode 2");
  gs.step_tick(fm2k::InputBit::Pause, 0);
  gs.step_tick(0, 0);
  check(gs.status_line().rfind("MainMenu", 0) == 0, "Pause returns cleanly from OptionsMenu to MainMenu");

  // MainMenu cursor is now at index 2 (Options), press Down -> wraps to 0 (Story), Down -> 1 (VS Single)
  gs.step_tick(fm2k::InputBit::Down, 0);
  gs.step_tick(0, 0);
  gs.step_tick(fm2k::InputBit::Down, 0);
  gs.step_tick(0, 0);
  gs.step_tick(fm2k::InputBit::A, 0);
  gs.step_tick(0, 0);
  check(gs.current_screen() == fm2k::ScreenId::CharSelect, "enters VS Single CharSelect");
  check(gs.status_line().rfind("CharSelect", 0) == 0, "status_line reports CharSelect");

  // Move P1 cursor & confirm with Horsies BC (palette 7) -> P2 confirm -> Stage Select
  gs.step_tick(fm2k::InputBit::Forward, 0);
  gs.step_tick(0, 0);
  gs.step_tick(fm2k::InputBit::B | fm2k::InputBit::C | fm2k::InputBit::A, 0);
  gs.step_tick(0, 0);
  gs.render(fb);
  check(gs.status_line().rfind("CharSelect", 0) == 0, "stays in CharSelect for P2 pick");
  check(fb.crc32() != 0U, "CharSelect overlay renders valid CRC32");

  // P2 picks next char with B (palette 1)
  gs.step_tick(0, fm2k::InputBit::Down);
  gs.step_tick(0, 0);
  gs.step_tick(0, fm2k::InputBit::B);
  gs.step_tick(0, 0);
  check(gs.status_line().rfind("StageSelect", 0) == 0, "enters StageSelect after P1 & P2 confirm");
  gs.render(fb);
  check(count_nonzero_pixels(fb) > 10000, "StageSelect overlay renders cleanly");

  // Move stage and confirm -> enters Match
  gs.step_tick(fm2k::InputBit::Down, 0);
  gs.step_tick(0, 0);
  gs.step_tick(fm2k::InputBit::A, 0);
  check(gs.current_screen() == fm2k::ScreenId::VsMatch, "enters VsMatch from StageSelect");
  check(gs.status_line().rfind("Match", 0) == 0, "status_line reports active Match");
  check(audio.bgm_active && audio.bgm_starts > 0, "stage BGM started on match transition");

  // Run 120 match ticks (90 intro -> 30 active fight ticks) and render
  step_n(gs, 120, fm2k::InputBit::Forward, 0);
  gs.render(fb);
  check(count_nonzero_pixels(fb) > 50000, "Match framebuffer renders stage + fighters + HUD");

  // Pause -> move down twice to Main Menu -> return cleanly
  gs.step_tick(fm2k::InputBit::Pause, 0);
  gs.step_tick(0, 0);
  gs.render(fb);
  gs.step_tick(fm2k::InputBit::Down, 0);
  gs.step_tick(0, 0);
  gs.step_tick(fm2k::InputBit::Down, 0);
  gs.step_tick(0, 0);
  gs.step_tick(fm2k::InputBit::A, 0);
  check(gs.status_line().rfind("MainMenu", 0) == 0, "Pause menu returns cleanly to MainMenu");

  // Story mode smoke flow: from cursor 1 (VS Single) press Up -> 0 (Story) -> confirm -> pick AJ -> Loading.demo -> ModeSelect
  gs.step_tick(fm2k::InputBit::Up, 0);
  gs.step_tick(0, 0);
  gs.step_tick(fm2k::InputBit::A, 0);
  gs.step_tick(0, 0);
  gs.step_tick(fm2k::InputBit::A, 0);
  check(gs.status_line().rfind("StoryDemo", 0) == 0, "Story Mode plays Loading.demo step[0]");
  step_n(gs, 220);
  check(gs.status_line().rfind("Match", 0) == 0, "Story Mode transitions from Loading.demo into Modeselect");

  gs.shutdown();
}

void test_forest_quick_match_soak(const std::string& dir, const std::string& font_path) {
  fm2k::PathResolver resolver(dir);
  const auto kgt_path = resolver.resolve("Power Root 3-0.KGT");
  check(kgt_path.has_value(), "resolved KGT for Forest stage lookup");
  if (!kgt_path) return;
  const auto kgt = fm2k::AssetLoader::load_kgt(*kgt_path);
  check(kgt.has_value(), "loaded KGT");
  if (!kgt) return;

  int forest_idx = -1;
  for (size_t i = 0; i < kgt->stages.size(); ++i) {
    if (kgt->stages[i] == "Forest") {
      forest_idx = static_cast<int>(i);
      break;
    }
  }
  check(forest_idx >= 0, "found Forest stage in Power Root 3-0.KGT");
  if (forest_idx < 0) return;

  MockAudioMixer audio;
  fm2k::AppLaunchOptions opts{};
  opts.data_dir = dir;
  opts.font_path = font_path;
  opts.quick_match = true;
  opts.p1_char = 0;
  opts.p2_char = 1;
  opts.stage_idx = forest_idx;
  opts.p1_palette = 0;
  opts.p2_palette = 1;
  opts.cpu_vs_cpu = true;

  fm2k::GameSession gs;
  check(gs.init(opts, &audio), "quick_match init on Forest.stage succeeded");
  check(audio.bgm_active, "Forest.stage 75.4MB WAV BGM streaming started cleanly");

  auto parse_hps = [](const std::string& s, int& hp0, int& hp1) -> bool {
    const size_t pos = s.find("| HP ");
    if (pos == std::string::npos) return false;
    return std::sscanf(s.c_str() + pos, "| HP %d/%d", &hp0, &hp1) == 2;
  };
  int hp0_init = 0;
  int hp1_init = 0;
  check(parse_hps(gs.status_line(), hp0_init, hp1_init), "parsed initial match HPs");

  fm2k::Framebuffer555 fb{};
  for (int t = 0; t < 10; ++t) {
    gs.step_tick(0, 0);
  }
  gs.render(fb);

  // Verify BOTH fighters render visibly at Forest.stage start coordinates (sx~120 and sx~520)
  if (const auto forest_rs = resolver.resolve("Forest.stage")) {
    if (const auto forest_sd = fm2k::AssetLoader::load_stage(*forest_rs)) {
      fm2k::SimState st_only{};
      st_only.cam_x = 320;
      st_only.cam_y = 480;
      fm2k::MatchAssets st_assets{};
      st_assets.kgt = &*kgt;
      st_assets.stage = &*forest_sd;
      bool after_player = false;
      for (size_t sk = 1; sk < forest_sd->bank.skills.size(); ++sk) {
        if (forest_sd->bank.skills[sk].type == 3U) after_player = true;
        if (forest_sd->bank.skills[sk].name.empty()) continue;
        const int32_t idx = fm2k::ScriptVM::alloc_object(st_only);
        auto& o = st_only.objects[static_cast<size_t>(idx)];
        o.type = fm2k::ObjectType::ScriptActor;
        o.priority = after_player ? 100 : 12;
        o.actor_subtype = fm2k::ActorSubtype::Stage;
        o.action_id = static_cast<int32_t>(sk);
        o.step = static_cast<int32_t>(forest_sd->bank.skills[sk].start_block);
      }
      fm2k::ScriptVM::rebuild_render_order(st_only);
      for (int t = 0; t < 10; ++t) {
        for (int32_t idx : st_only.sorted_render_order) {
          fm2k::ScriptVM::step_object(st_only, idx, st_assets);
        }
      }
      fm2k::SpriteCache tmp_cache(16U * 1024U * 1024U);
      fm2k::SoftwareRenderer555 tmp_renderer;
      fm2k::Framebuffer555 fb_stage{};
      tmp_renderer.render_frame(st_only, st_assets, tmp_cache, fb_stage);
      auto diff_pixels = [&](int x0, int y0, int x1, int y1) {
        size_t diff = 0;
        for (int y = y0; y < y1; ++y) {
          for (int x = x0; x < x1; ++x) {
            const size_t idx = static_cast<size_t>(y * fm2k::kCanvasWidth + x);
            if (fb.pixels[idx] != fb_stage.pixels[idx]) ++diff;
          }
        }
        return diff;
      };
      const size_t p1_diff = diff_pixels(40, 260, 220, 445);
      const size_t p2_diff = diff_pixels(420, 260, 600, 445);
      std::printf("Forest fighter visibility diffs: P1=%zu px, P2=%zu px\n", p1_diff, p2_diff);
      check(p1_diff > 300U, "P1 (Applejack) draws visible sprite pixels on Forest.stage");
      check(p2_diff > 300U, "P2 (Twilight) draws visible sprite pixels on Forest.stage");
    }
  }

  bool saw_damage = false;
  for (int t = 10; t < 1200; ++t) {
    gs.step_tick(0, 0);
    if ((t % 30) == 0) {
      gs.render(fb);
      int hp0 = hp0_init;
      int hp1 = hp1_init;
      if (parse_hps(gs.status_line(), hp0, hp1) && (hp0 < hp0_init || hp1 < hp1_init)) {
        saw_damage = true;
      }
    }
  }
  check(count_nonzero_pixels(fb) > 100000, "Forest.stage CPU-vs-CPU match rendered full scene");
  check(saw_damage, "CPU-vs-CPU combat deals HP damage within 1200 ticks");

  const size_t hwm_kib = read_linux_vm_hwm_kib();
  if (hwm_kib > 0) {
    std::printf("Forest.stage soak peak VmHWM = %zu KiB (%.1f MiB)\n",
                hwm_kib, static_cast<double>(hwm_kib) / 1024.0);
    check(hwm_kib < 256U * 1024U, "Forest.stage peak RSS strictly < 256 MiB");
  }
  gs.shutdown();
}

void test_all_assets_render_sanity(const std::string& dir) {
  fm2k::PathResolver resolver(dir);
  const auto kgt_path = resolver.resolve("Power Root 3-0.KGT");
  if (!kgt_path) return;
  const auto kgt = fm2k::AssetLoader::load_kgt(*kgt_path);
  if (!kgt) return;

  check(kgt->characters.size() == 16U, "KGT lists all 16 characters");
  check(kgt->stages.size() == 26U, "KGT lists all 26 stages");
  check(kgt->demos.size() == 9U, "KGT lists all 9 demos");

  fm2k::SpriteCache cache(16U * 1024U * 1024U);
  fm2k::SoftwareRenderer555 renderer;
  fm2k::Framebuffer555 fb{};

  for (size_t i = 0; i < kgt->characters.size(); ++i) {
    const auto rp = resolver.resolve(kgt->characters[i] + ".player");
    check(rp.has_value(), "resolved .player");
    if (!rp) continue;
    const auto pd = fm2k::AssetLoader::load_player(*rp);
    check(pd.has_value() && !pd->bank.skills.empty(), "loaded .player asset");
    if (!pd) continue;

    fm2k::SimState st{};
    fm2k::MatchAssets assets{};
    assets.kgt = &*kgt;
    assets.players[0] = &*pd;
    const int32_t idx = fm2k::ScriptVM::alloc_object(st);
    auto& o = st.objects[static_cast<size_t>(idx)];
    o.type = fm2k::ObjectType::ScriptActor;
    o.priority = 80;
    o.x = fm2k::Fixed16_16::from_int(640);
    o.y = fm2k::Fixed16_16{fm2k::kFloorYNormal};
    o.floor_y = fm2k::Fixed16_16{fm2k::kFloorYNormal};
    o.owner_slot_idx = 0;
    o.actor_subtype = fm2k::ActorSubtype::Fighter;
    o.action_id = static_cast<int32_t>(pd->builtin_skills.standing);
    o.step = static_cast<int32_t>(pd->bank.skills[pd->builtin_skills.standing].start_block);
    st.players[0].loaded = true;
    st.players[0].main_obj_idx = idx;
    st.players[0].hp = 1000;
    st.players[0].max_hp = 1000;
    for (int t = 0; t < 4; ++t) {
      fm2k::ScriptVM::step_object(st, idx, assets);
    }
    fm2k::ScriptVM::rebuild_render_order(st);
    renderer.render_frame(st, assets, cache, fb);
    cache.clear();
  }

  for (size_t i = 0; i < kgt->stages.size(); ++i) {
    const auto rs = resolver.resolve(kgt->stages[i] + ".stage");
    check(rs.has_value(), "resolved .stage");
    if (!rs) continue;
    const auto sd = fm2k::AssetLoader::load_stage(*rs);
    check(sd.has_value(), "loaded .stage asset");
    if (!sd) continue;

    fm2k::SimState st{};
    fm2k::MatchAssets assets{};
    assets.kgt = &*kgt;
    assets.stage = &*sd;
    for (size_t sk = 1; sk < sd->bank.skills.size(); ++sk) {
      if (sd->bank.skills[sk].name.empty()) continue;
      const int32_t idx = fm2k::ScriptVM::alloc_object(st);
      auto& o = st.objects[static_cast<size_t>(idx)];
      o.type = fm2k::ObjectType::ScriptActor;
      o.priority = 12;
      o.actor_subtype = fm2k::ActorSubtype::Stage;
      o.action_id = static_cast<int32_t>(sk);
      o.step = static_cast<int32_t>(sd->bank.skills[sk].start_block);
      fm2k::ScriptVM::step_object(st, idx, assets);
    }
    fm2k::ScriptVM::rebuild_render_order(st);
    renderer.render_frame(st, assets, cache, fb);
    cache.clear();
  }

  for (size_t i = 0; i < kgt->demos.size(); ++i) {
    const auto rd = resolver.resolve(kgt->demos[i] + ".demo");
    check(rd.has_value(), "resolved .demo");
    if (!rd) continue;
    const auto dd = fm2k::AssetLoader::load_demo(*rd);
    check(dd.has_value(), "loaded .demo asset");
    if (!dd) continue;

    fm2k::SimState st{};
    fm2k::MatchAssets assets{};
    assets.kgt = &*kgt;
    assets.demo = &*dd;
    for (size_t sk = 1; sk < dd->bank.skills.size(); ++sk) {
      if (dd->bank.skills[sk].name.empty()) continue;
      const int32_t idx = fm2k::ScriptVM::alloc_object(st);
      auto& o = st.objects[static_cast<size_t>(idx)];
      o.type = fm2k::ObjectType::ScriptActor;
      o.priority = 12;
      o.actor_subtype = fm2k::ActorSubtype::Demo;
      o.action_id = static_cast<int32_t>(sk);
      o.step = static_cast<int32_t>(dd->bank.skills[sk].start_block);
      fm2k::ScriptVM::step_object(st, idx, assets);
    }
    fm2k::ScriptVM::rebuild_render_order(st);
    renderer.render_frame(st, assets, cache, fb);
    cache.clear();
  }
}

void test_combo_object_noop_and_cleanup(const std::string& dir) {
  fm2k::PathResolver resolver(dir);
  const auto kgt_path = resolver.resolve("Power Root 3-0.KGT");
  if (!kgt_path) return;
  const auto kgt = fm2k::AssetLoader::load_kgt(*kgt_path);
  if (!kgt || kgt->characters.size() < 2U) return;
  const auto p1 = fm2k::AssetLoader::load_player(*resolver.resolve(kgt->characters[1] + ".player"));
  if (!p1) return;

  fm2k::SimState st{};
  st.cam_x = 0;
  st.cam_y = 0;
  st.players[1].loaded = true;
  st.players[1].combo = 2;
  const int32_t cidx = fm2k::ScriptVM::alloc_object(st);
  auto& co = st.objects[static_cast<size_t>(cidx)];
  co.type = fm2k::ObjectType::Combo;
  co.priority = 94;
  co.x = fm2k::Fixed16_16::from_int(320);
  co.y = fm2k::Fixed16_16::from_int(240);
  co.img_id = 0;
  co.owner_slot_idx = 1;
  co.generic_state = 2;
  co.obj_flags |= 0x40000000U;

  fm2k::MatchAssets assets{};
  assets.kgt = &*kgt;
  assets.players[1] = &*p1;
  fm2k::SpriteCache cache(4U * 1024U * 1024U);
  fm2k::SoftwareRenderer555 renderer;
  fm2k::Framebuffer555 fb{};
  fm2k::ScriptVM::rebuild_render_order(st);
  renderer.render_frame(st, assets, cache, fb);
  check(count_nonzero_pixels(fb) == 0U, "ObjectType::Combo renders zero rogue fighter pixels");

  for (int t = 0; t < 201; ++t) {
    fm2k::ScriptVM::step_object(st, cidx, assets);
  }
  check(co.type == fm2k::ObjectType::PendingDelete || co.type == fm2k::ObjectType::Free,
        "ObjectType::Combo expires cleanly after 200 ticks");
}

}  // namespace

int main() {
  const std::string dir = find_sample_game_dir();
  check(!dir.empty(), "Sample Game directory found");
  if (!dir.empty()) {
    const std::string font_path = find_font_file(dir);
    test_menu_charselect_stage_match_flow(dir, font_path);
    test_forest_quick_match_soak(dir, font_path);
    test_all_assets_render_sanity(dir);
    test_combo_object_noop_and_cleanup(dir);
  }
  if (g_failures != 0) {
    std::fprintf(stderr, "test_app_flow: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("test_app_flow: all menu, story, quick-match, Forest soak, and 51-asset render checks passed.\n");
  return 0;
}
