#include "game_session.hpp"

#include "fm2k/audio.hpp"
#include "fm2k/combat.hpp"
#include "fm2k/core.hpp"
#include "fm2k/formats.hpp"
#include "fm2k/input.hpp"
#include "fm2k/render.hpp"
#include "fm2k/types.hpp"
#include "fm2k/vm.hpp"
#include "../render/font_renderer.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace fm2k::app_detail {

struct KgtSlotPos {
  int32_t x = 0;
  int32_t y = 0;
  int32_t step_x = 0;
  int32_t step_y = 0;
};

struct DemoSpawnInfo {
  int32_t duration_ticks = 0;
  bool skippable = true;
};

void clear_scene_objects(SimState& state, bool clear_players);
KgtSlotPos kgt_pos_of(const KgtData& kgt, uint16_t skill_id);
int32_t spawn_kgt_skill(
    SimState& state,
    const KgtData& kgt,
    uint16_t skill_id,
    int32_t priority,
    int32_t x_px,
    int32_t y_px,
    int32_t tag);
DemoSpawnInfo spawn_demo_scene(SimState& state, const DemoData& demo, IAudioMixer* audio);
void spawn_stage_scene(SimState& state, const StageData& stage, IAudioMixer* audio);
void trigger_bank_sfx(
    IAudioMixer* audio,
    const MatchAssets& assets,
    ActorSubtype subtype,
    int32_t slot,
    uint16_t sound_idx);

}  // namespace fm2k::app_detail

namespace fm2k {

namespace {

enum class SessionScene : int32_t {
  TitleDemo = 0,
  MainMenu = 1,
  CharSelect = 2,
  StageSelect = 3,
  OptionsMenu = 4,
  StoryDemo = 5,
  Match = 6,
  ContinueScreen = 7,
  MatchResultMenu = 8,
};

constexpr uint32_t kActionButtonMask =
    InputBit::A | InputBit::B | InputBit::C | InputBit::D | InputBit::E | InputBit::F;

bool kgt_skill_has_opcode_i(const CommonBank& bank, uint16_t skill_id) {
  if (skill_id == 0U || skill_id >= bank.skills.size()) return false;
  const uint32_t sb = bank.skills[skill_id].start_block;
  const uint32_t eb = (static_cast<size_t>(skill_id) + 1U < bank.skills.size())
                          ? bank.skills[static_cast<size_t>(skill_id) + 1U].start_block
                          : static_cast<uint32_t>(bank.blocks.size());
  for (uint32_t b = sb; b < eb && b < bank.blocks.size(); ++b) {
    if (bank.blocks[b].opcode() == Opcode::I) return true;
  }
  return false;
}

std::string prettify_name(std::string s) {
  for (char& ch : s) {
    if (ch == '_') ch = ' ';
  }
  return s;
}

void fill_solid_555(Framebuffer555& fb, int32_t x, int32_t y, int32_t w, int32_t h, uint16_t color, bool half_alpha) {
  const int32_t x0 = std::max<int32_t>(0, x);
  const int32_t y0 = std::max<int32_t>(0, y);
  const int32_t x1 = std::min<int32_t>(kCanvasWidth, x + w);
  const int32_t y1 = std::min<int32_t>(kCanvasHeight, y + h);
  for (int32_t py = y0; py < y1; ++py) {
    uint16_t* row = fb.pixels.data() + static_cast<size_t>(py) * kCanvasWidth;
    for (int32_t px = x0; px < x1; ++px) {
      if (half_alpha) {
        row[px] = static_cast<uint16_t>(((row[px] >> 1U) & 0x3DEFU) + ((color >> 1U) & 0x3DEFU));
      } else {
        row[px] = color;
      }
    }
  }
}

void draw_rect_outline_555(Framebuffer555& fb, int32_t x, int32_t y, int32_t w, int32_t h, uint16_t color) {
  fill_solid_555(fb, x, y, w, 2, color, false);
  fill_solid_555(fb, x, y + h - 2, w, 2, color, false);
  fill_solid_555(fb, x, y, 2, h, color, false);
  fill_solid_555(fb, x + w - 2, y, 2, h, color, false);
}

struct MenuNavState {
  uint32_t prev_raw = 0;
  std::array<int32_t, 4> dir_hold{};  // L, R, U, D

  uint32_t step(uint32_t raw) {
    uint32_t triggered = raw & ~prev_raw;
    for (int d = 0; d < 4; ++d) {
      const uint32_t bit = 1U << static_cast<uint32_t>(d);
      if ((raw & bit) != 0U) {
        dir_hold[static_cast<size_t>(d)] += 1;
        if (dir_hold[static_cast<size_t>(d)] >= 28 &&
            (dir_hold[static_cast<size_t>(d)] - 28) % 6 == 0) {
          triggered |= bit;
        }
      } else {
        dir_hold[static_cast<size_t>(d)] = 0;
      }
    }
    prev_raw = raw;
    return triggered;
  }

  void reset() {
    // Preserve prev_raw so held buttons across scene changes don't re-trigger on tick 0
    dir_hold.fill(0);
  }
};

}  // namespace

struct GameSession::Impl {
  AppLaunchOptions opts{};
  IAudioMixer* audio = nullptr;
  std::unique_ptr<PathResolver> resolver;
  GameIni game_ini{};
  HorsiesIni horsies_ini{};
  std::unique_ptr<HorsiesPaletteMatcher> horsies;
  std::unique_ptr<KgtData> kgt;
  std::unique_ptr<DemoData> demo;
  std::unique_ptr<StageData> stage;
  std::array<std::unique_ptr<PlayerData>, kMaxPlayerSlots> players{};
  SpriteCache sprite_cache{32u * 1024u * 1024u};
  SoftwareRenderer555 renderer{};
  render::FontRenderer font{};
  SimState sim{};

  SessionScene scene = SessionScene::TitleDemo;
  bool quit_requested = false;
  int32_t playable_char_count = 0;

  // Demo timers
  int32_t demo_timer = 0;
  bool demo_skippable = true;
  int32_t demo_grace = 0;

  // Menu state
  std::vector<int32_t> main_menu_modes;
  int32_t main_menu_cursor = 0;
  int32_t main_cursor_obj = -1;

  // Character / Stage Select state
  int32_t p1_sel_char = 0;
  int32_t p2_sel_char = 1;
  uint32_t p1_sel_pal = 0;
  uint32_t p2_sel_pal = 1;
  bool p1_confirmed = false;
  bool p2_confirmed = false;
  bool p2_is_cpu_sel = true;
  int32_t p1_cursor_obj = -1;
  int32_t p2_cursor_obj = -1;
  int32_t p1_pic_obj = -1;
  int32_t p2_pic_obj = -1;
  std::array<int32_t, 2> loaded_sel_char{-1, -1};
  int32_t sel_stage_idx = 0;
  int32_t pause_fade_obj = -1;
  int32_t pause_menu_obj = -1;
  std::array<uint8_t, kMaxObjects> pre_pause_alive{};

  // Match & Story progression
  int32_t story_char_idx = 0;
  int32_t story_step = -1;
  int32_t story_preserved_p0_hp = 1000;
  bool story_last_won = false;
  int32_t continues_left = 3;
  int32_t continue_cursor = 0;
  int32_t continue_cursor_obj = -1;

  std::array<int32_t, 2> wins{};
  int32_t match_phase_timer = 0;
  int32_t round_over_stage = 0;
  int32_t round_winner_side = -1;
  int32_t intro_stage = 0;
  int32_t char_confirm_timer = 0;
  int32_t pause_cursor = 0;
  int32_t result_cursor = 0;

  // Match HUD object indices
  int32_t banner_obj_idx = -1;
  std::array<int32_t, 2> timer_digit_objs{-1, -1};
  std::array<int32_t, 2> sp_digit_objs{-1, -1};
  std::array<std::vector<int32_t>, 2> win_mark_objs{};
  int32_t last_displayed_sec = -1;
  std::array<int32_t, 2> last_displayed_sp{-1, -1};
  std::array<int32_t, 2> last_displayed_wins{-1, -1};

  MenuNavState nav1{};
  MenuNavState nav2{};

  MatchAssets current_assets() const {
    MatchAssets a{};
    a.kgt = kgt.get();
    a.stage = stage.get();
    a.demo = demo.get();
    for (size_t i = 0; i < kMaxPlayerSlots; ++i) {
      a.players[i] = players[i].get();
    }
    return a;
  }

  static void vm_sound_cb(void* user, ActorSubtype subtype, int32_t slot, uint16_t sound_idx) {
    auto* self = static_cast<Impl*>(user);
    if (!self || !self->audio) return;
    app_detail::trigger_bank_sfx(self->audio, self->current_assets(), subtype, slot, sound_idx);
  }

  void unload_transient_assets() {
    if (audio) {
      audio->stop_bgm();
    }
    sprite_cache.clear();
    demo.reset();
    stage.reset();
    for (auto& p : players) {
      p.reset();
    }
    p1_pic_obj = -1;
    p2_pic_obj = -1;
    loaded_sel_char = {-1, -1};
    pause_fade_obj = -1;
    pause_menu_obj = -1;
    pre_pause_alive.fill(0);
    continue_cursor_obj = -1;
    banner_obj_idx = -1;
    timer_digit_objs = {-1, -1};
    sp_digit_objs = {-1, -1};
    win_mark_objs[0].clear();
    win_mark_objs[1].clear();
    last_displayed_sec = -1;
    last_displayed_sp = {-1, -1};
    last_displayed_wins = {-1, -1};
  }

  void play_kgt_sfx_safe(uint16_t idx) {
    if (!audio || !kgt) return;
    app_detail::trigger_bank_sfx(audio, current_assets(), ActorSubtype::KgtHud, 0, idx);
  }

  void load_and_spawn_demo_by_name(std::string_view stem) {
    unload_transient_assets();
    app_detail::clear_scene_objects(sim, true);
    demo_timer = 0;
    demo_skippable = true;
    demo_grace = 0;

    std::string fname = std::string(stem);
    if (fname.size() < 5 || fname.substr(fname.size() - 5) != ".demo") {
      fname += ".demo";
    }
    const auto resolved = resolver->resolve(fname);
    if (resolved) {
      if (auto loaded_demo = AssetLoader::load_demo(*resolved)) {
        demo = std::make_unique<DemoData>(std::move(*loaded_demo));
        const auto info = app_detail::spawn_demo_scene(sim, *demo, audio);
        demo_timer = info.duration_ticks;
        demo_skippable = info.skippable;
      }
    }
  }

  void load_and_spawn_demo_1based(uint8_t kgt_demo_idx) {
    if (!kgt || kgt_demo_idx == 0 || static_cast<size_t>(kgt_demo_idx - 1U) >= kgt->demos.size()) {
      return;
    }
    load_and_spawn_demo_by_name(kgt->demos[static_cast<size_t>(kgt_demo_idx - 1U)]);
  }

  void enter_title_demo() {
    scene = SessionScene::TitleDemo;
    sim.screen_id = ScreenId::TitleDemo;
    sim.round_num = 0;
    nav1.reset();
    nav2.reset();
    if (kgt && kgt->screens[5] != 0) {
      load_and_spawn_demo_1based(kgt->screens[5]);
    } else {
      enter_main_menu();
    }
  }

  void enter_main_menu() {
    scene = SessionScene::MainMenu;
    sim.screen_id = ScreenId::TitleDemo;
    nav1.reset();
    nav2.reset();
    load_and_spawn_demo_1based(kgt ? kgt->screens[0] : 1);

    main_menu_modes.clear();
    if (kgt) {
      if ((kgt->base_flags & 0x04U) != 0U) main_menu_modes.push_back(0);
      if ((kgt->base_flags & 0x08U) != 0U) main_menu_modes.push_back(1);
      if ((kgt->base_flags & 0x10U) != 0U) main_menu_modes.push_back(2);
    }
    if (main_menu_modes.empty()) {
      main_menu_modes = {0, 1, 2};
    }
    if (main_menu_cursor >= static_cast<int32_t>(main_menu_modes.size())) {
      main_menu_cursor = 0;
    }

    main_cursor_obj = -1;
    if (kgt && kgt->builtin_skills[78] != 0U) {
      main_cursor_obj = app_detail::spawn_kgt_skill(sim, *kgt, kgt->builtin_skills[78], 101, 0, 0, 0);
      sync_main_menu_cursor_pos();
    }
    ScriptVM::rebuild_render_order(sim);
  }

  void sync_main_menu_cursor_pos() {
    if (!kgt || main_cursor_obj < 0 || main_cursor_obj >= kMaxObjects || main_menu_modes.empty()) {
      return;
    }
    const int32_t mode = main_menu_modes[static_cast<size_t>(main_menu_cursor)];
    uint16_t pos_skill = kgt->builtin_skills[79];
    if (mode == 1) pos_skill = kgt->builtin_skills[80];
    else if (mode == 2) pos_skill = kgt->builtin_skills[88];
    const auto p = app_detail::kgt_pos_of(*kgt, pos_skill);
    sim.objects[static_cast<size_t>(main_cursor_obj)].x = Fixed16_16::from_int(p.x);
    sim.objects[static_cast<size_t>(main_cursor_obj)].y = Fixed16_16::from_int(p.y);
  }

  void enter_char_select(GameMode mode) {
    sim.mode = mode;
    if (mode == GameMode::VsTeam) {
      scene = SessionScene::OptionsMenu;
      sim.screen_id = ScreenId::StoryMatch;
      load_and_spawn_demo_1based(kgt ? kgt->screens[3] : 7);
      nav1.reset();
      nav2.reset();
      return;
    }

    scene = SessionScene::CharSelect;
    sim.screen_id = ScreenId::CharSelect;
    nav1.reset();
    nav2.reset();
    const uint8_t demo_id = (mode == GameMode::ArcadeStory)
                                ? (kgt ? kgt->screens[1] : 3)
                                : (kgt ? kgt->screens[2] : 2);
    load_and_spawn_demo_1based(demo_id);
    // Match ObjType10_CharSelect (0x00406fc0): cam_x = 0, cam_y = 480
    sim.cam_x = 0;
    sim.cam_y = 480;

    p1_confirmed = false;
    p2_confirmed = (mode == GameMode::ArcadeStory);
    p2_is_cpu_sel = true;
    p1_sel_char = std::clamp<int32_t>(p1_sel_char, 0, std::max<int32_t>(0, playable_char_count - 1));
    p2_sel_char = std::clamp<int32_t>(p2_sel_char, 0, std::max<int32_t>(0, playable_char_count - 1));

    sim.input = InputRingBuffer{};
    char_confirm_timer = 0;
    p1_cursor_obj = -1;
    p2_cursor_obj = -1;
    if (kgt) {
      if (kgt->builtin_skills[84] != 0U) {
        p1_cursor_obj = app_detail::spawn_kgt_skill(sim, *kgt, kgt->builtin_skills[84], 102, 0, 0, 0);
      }
      if (mode == GameMode::VsSingle && kgt->builtin_skills[85] != 0U) {
        p2_cursor_obj = app_detail::spawn_kgt_skill(sim, *kgt, kgt->builtin_skills[85], 102, 0, 0, 0);
      }
      sync_char_cursors();
      sync_char_select_preview(0, p1_sel_char, p1_sel_pal);
      if (mode == GameMode::VsSingle) {
        sync_char_select_preview(1, p2_sel_char, p2_sel_pal);
      }
    }
    ScriptVM::rebuild_render_order(sim);
  }

  void sync_char_select_preview(int32_t slot, int32_t char_idx, uint32_t pal_idx) {
    if (!kgt || slot < 0 || slot >= 2) return;
    if (char_idx < 0 || char_idx >= static_cast<int32_t>(kgt->characters.size())) return;

    if (loaded_sel_char[static_cast<size_t>(slot)] != char_idx || !players[static_cast<size_t>(slot)]) {
      for (int32_t i = 0; i < kMaxObjects; ++i) {
        Object& obj = sim.objects[static_cast<size_t>(i)];
        if (obj.type == ObjectType::ScriptActor &&
            obj.owner_slot_idx == slot &&
            (obj.actor_subtype == ActorSubtype::SubObject || obj.actor_subtype == ActorSubtype::OverlayChild)) {
          obj.type = ObjectType::PendingDelete;
        }
      }
      if (slot == 0) p1_pic_obj = -1;
      else p2_pic_obj = -1;

      sprite_cache.clear();
      const std::string fname = kgt->characters[static_cast<size_t>(char_idx)] + ".player";
      if (auto rp = resolver->resolve(fname)) {
        if (auto pd = AssetLoader::load_player(*rp)) {
          players[static_cast<size_t>(slot)] = std::make_unique<PlayerData>(std::move(*pd));
        }
      }
      loaded_sel_char[static_cast<size_t>(slot)] = char_idx;
    }

    PlayerSlot& ps = sim.players[static_cast<size_t>(slot)];
    ps.loaded = (players[static_cast<size_t>(slot)] != nullptr);
    ps.char_id = char_idx;
    ps.palette_idx = pal_idx % kMaxPalettes;

    const auto& pd = players[static_cast<size_t>(slot)];
    if (!pd) return;
    const uint16_t pic_sk = pd->builtin_skills.char_select_pic;
    if (pic_sk == 0U || pic_sk >= pd->bank.skills.size()) return;

    int32_t& pic_ref = (slot == 0) ? p1_pic_obj : p2_pic_obj;
    if (pic_ref < 0 || pic_ref >= kMaxObjects ||
        sim.objects[static_cast<size_t>(pic_ref)].type == ObjectType::Free ||
        sim.objects[static_cast<size_t>(pic_ref)].type == ObjectType::PendingDelete) {
      const auto& ss = kgt->selection_screen;
      const int32_t idx = ScriptVM::alloc_object(sim);
      Object& o = sim.objects[static_cast<size_t>(idx)];
      o.type = ObjectType::ScriptActor;
      o.priority = 80;
      o.x = Fixed16_16::from_int(slot == 0 ? static_cast<int32_t>(ss.p1_cursor_x) : static_cast<int32_t>(ss.p2_cursor_x));
      o.y = Fixed16_16::from_int((slot == 0 ? static_cast<int32_t>(ss.p1_cursor_y) : static_cast<int32_t>(ss.p2_cursor_y)) + 480);
      o.img_id = -1;
      o.owner_slot_idx = slot;
      o.facing = (slot == 1) ? 1 : 0;
      o.actor_subtype = ActorSubtype::SubObject;
      o.obj_flags = 0x40000000U;
      o.action_id = static_cast<int32_t>(pic_sk);
      o.step = static_cast<int32_t>(pd->bank.skills[pic_sk].start_block);
      pic_ref = idx;
      ScriptVM::rebuild_render_order(sim);
    }
  }

  void sync_char_cursors() {
    if (!kgt) return;
    const auto& ss = kgt->selection_screen;
    const int32_t cols = std::max<int32_t>(1, static_cast<int32_t>(ss.columns));
    auto grid_pos = [&](int32_t idx, int32_t& ox, int32_t& oy) {
      const int32_t c = idx % cols;
      const int32_t r = idx / cols;
      ox = static_cast<int32_t>(ss.char_start_x) + c * static_cast<int32_t>(ss.dist_x);
      oy = static_cast<int32_t>(ss.char_start_y) + r * static_cast<int32_t>(ss.dist_y);
    };
    if (p1_cursor_obj >= 0 && p1_cursor_obj < kMaxObjects) {
      int32_t x = 0, y = 0;
      grid_pos(p1_sel_char, x, y);
      sim.objects[static_cast<size_t>(p1_cursor_obj)].x = Fixed16_16::from_int(x);
      sim.objects[static_cast<size_t>(p1_cursor_obj)].y = Fixed16_16::from_int(y);
    }
    if (p2_cursor_obj >= 0 && p2_cursor_obj < kMaxObjects) {
      int32_t x = 0, y = 0;
      grid_pos(p2_sel_char, x, y);
      sim.objects[static_cast<size_t>(p2_cursor_obj)].x = Fixed16_16::from_int(x);
      sim.objects[static_cast<size_t>(p2_cursor_obj)].y = Fixed16_16::from_int(y);
    }
  }

  void enter_stage_select() {
    scene = SessionScene::StageSelect;
    sim.screen_id = ScreenId::CharSelect;
    nav1.reset();
    nav2.reset();
    if (kgt && !kgt->stages.empty()) {
      sel_stage_idx = std::clamp<int32_t>(sel_stage_idx, 0, static_cast<int32_t>(kgt->stages.size()) - 1);
    }
  }

  void spawn_match_hud() {
    if (!kgt) return;
    const auto& bi = kgt->builtin_skills;
    // Global KGT HUD frames & overlays (57..66: Top HUD frame, SP frames, Center badge, etc.)
    for (size_t i = 57; i <= 66; ++i) {
      if (bi[i] != 0U && kgt_skill_has_opcode_i(kgt->bank, bi[i])) {
        app_detail::spawn_kgt_skill(sim, *kgt, bi[i], 101, 0, 0, 0);
      }
    }
    app_detail::spawn_kgt_skill(sim, *kgt, bi[67], 102, 0, 0, 10);
    app_detail::spawn_kgt_skill(sim, *kgt, bi[68], 102, 0, 0, 11);
    app_detail::spawn_kgt_skill(sim, *kgt, bi[69], 102, 0, 0, 20);
    app_detail::spawn_kgt_skill(sim, *kgt, bi[70], 102, 0, 0, 21);

    // Character portraits (1P & 2P Face)
    auto spawn_face = [&](int32_t slot_idx, uint16_t pos_skill) {
      if (!players[static_cast<size_t>(slot_idx)]) return;
      const uint16_t fskill = players[static_cast<size_t>(slot_idx)]->builtin_skills.stage_face_pic;
      if (fskill == 0U || fskill >= players[static_cast<size_t>(slot_idx)]->bank.skills.size()) return;
      const auto p = app_detail::kgt_pos_of(*kgt, pos_skill);
      const int32_t idx = ScriptVM::alloc_object(sim);
      Object& o = sim.objects[static_cast<size_t>(idx)];
      o.type = ObjectType::ScriptActor;
      o.priority = 102;
      o.x = Fixed16_16::from_int(p.x);
      o.y = Fixed16_16::from_int(p.y);
      o.img_id = -1;
      o.owner_slot_idx = slot_idx;
      o.facing = (slot_idx == 1) ? 1 : 0;
      o.actor_subtype = ActorSubtype::SubObject;
      o.action_id = static_cast<int32_t>(fskill);
      o.step = static_cast<int32_t>(players[static_cast<size_t>(slot_idx)]->bank.skills[fskill].start_block);
    };
    spawn_face(0, bi[72]);
    spawn_face(1, bi[73]);

    // Timer digits (2 digits centered around tpos.x, or unlimited)
    const auto tpos = app_detail::kgt_pos_of(*kgt, bi[71]);
    if (sim.round_timer_cs < 0) {
      timer_digit_objs[0] = app_detail::spawn_kgt_skill(sim, *kgt, bi[34], 102, tpos.x, tpos.y, 0);
      timer_digit_objs[1] = -1;
    } else {
      const int32_t half_step = tpos.step_x / 2;
      timer_digit_objs[0] = app_detail::spawn_kgt_skill(sim, *kgt, bi[35], 102, tpos.x - half_step, tpos.y, 0);
      timer_digit_objs[1] = app_detail::spawn_kgt_skill(
          sim, *kgt, bi[35], 102, tpos.x + half_step, tpos.y + tpos.step_y, 0);
    }

    // Special Stock digits (1P & 2P)
    const auto sp0 = app_detail::kgt_pos_of(*kgt, bi[74]);
    const auto sp1 = app_detail::kgt_pos_of(*kgt, bi[75]);
    sp_digit_objs[0] = app_detail::spawn_kgt_skill(sim, *kgt, bi[45], 102, sp0.x, sp0.y, 0);
    sp_digit_objs[1] = app_detail::spawn_kgt_skill(sim, *kgt, bi[45], 102, sp1.x, sp1.y, 0);

    // Win marks
    win_mark_objs[0].clear();
    win_mark_objs[1].clear();
    for (int side = 0; side < 2; ++side) {
      const auto wp = app_detail::kgt_pos_of(*kgt, side == 0 ? bi[76] : bi[77]);
      for (int32_t r = 0; r < sim.target_rounds; ++r) {
        const uint16_t sk = (r < wins[static_cast<size_t>(side)]) ? bi[55] : bi[56];
        const int32_t mx = wp.x + wp.step_x * r;
        const int32_t my = wp.y + wp.step_y * r;
        win_mark_objs[static_cast<size_t>(side)].push_back(
            app_detail::spawn_kgt_skill(sim, *kgt, sk, 102, mx, my, 0));
      }
    }
    last_displayed_sec = -1;
    last_displayed_sp = {-1, -1};
    last_displayed_wins = wins;
    sync_hud_dynamic_elements();
  }

  void sync_hud_dynamic_elements() {
    if (!kgt) return;
    const auto& bi = kgt->builtin_skills;
    if (sim.round_timer_cs >= 0) {
      const int32_t sec = std::clamp<int32_t>((sim.round_timer_cs + 99) / 100, 0, 99);
      if (sec != last_displayed_sec) {
        last_displayed_sec = sec;
        const int32_t d1 = sec / 10;
        const int32_t d0 = sec % 10;
        auto set_kgt_skill = [&](int32_t obj_idx, uint16_t sk) {
          if (obj_idx < 0 || obj_idx >= kMaxObjects || sk == 0U || sk >= kgt->bank.skills.size()) return;
          Object& o = sim.objects[static_cast<size_t>(obj_idx)];
          o.action_id = static_cast<int32_t>(sk);
          o.step = static_cast<int32_t>(kgt->bank.skills[sk].start_block);
          o.step_timer = 0;
        };
        const auto tpos = app_detail::kgt_pos_of(*kgt, bi[71]);
        const int32_t half_step = tpos.step_x / 2;
        if (sec < 10) {
          if (timer_digit_objs[0] >= 0 && timer_digit_objs[0] < kMaxObjects) {
            sim.objects[static_cast<size_t>(timer_digit_objs[0])].x = Fixed16_16::from_int(10000);
          }
          if (timer_digit_objs[1] >= 0 && timer_digit_objs[1] < kMaxObjects) {
            sim.objects[static_cast<size_t>(timer_digit_objs[1])].x = Fixed16_16::from_int(tpos.x);
            sim.objects[static_cast<size_t>(timer_digit_objs[1])].y = Fixed16_16::from_int(tpos.y);
          }
        } else {
          if (timer_digit_objs[0] >= 0 && timer_digit_objs[0] < kMaxObjects) {
            sim.objects[static_cast<size_t>(timer_digit_objs[0])].x = Fixed16_16::from_int(tpos.x - half_step);
            sim.objects[static_cast<size_t>(timer_digit_objs[0])].y = Fixed16_16::from_int(tpos.y);
          }
          if (timer_digit_objs[1] >= 0 && timer_digit_objs[1] < kMaxObjects) {
            sim.objects[static_cast<size_t>(timer_digit_objs[1])].x = Fixed16_16::from_int(tpos.x + half_step);
            sim.objects[static_cast<size_t>(timer_digit_objs[1])].y = Fixed16_16::from_int(tpos.y + tpos.step_y);
          }
        }
        set_kgt_skill(timer_digit_objs[0], bi[static_cast<size_t>(35 + d1)]);
        set_kgt_skill(timer_digit_objs[1], bi[static_cast<size_t>(35 + d0)]);
      }
    }
    for (int side = 0; side < 2; ++side) {
      const int32_t bars = std::clamp<int32_t>(sim.players[static_cast<size_t>(side)].sp_bars, 0, 9);
      if (bars != last_displayed_sp[static_cast<size_t>(side)]) {
        last_displayed_sp[static_cast<size_t>(side)] = bars;
        const int32_t obj_idx = sp_digit_objs[static_cast<size_t>(side)];
        const uint16_t sk = bi[static_cast<size_t>(45 + bars)];
        if (obj_idx >= 0 && obj_idx < kMaxObjects && sk < kgt->bank.skills.size()) {
          Object& o = sim.objects[static_cast<size_t>(obj_idx)];
          o.action_id = static_cast<int32_t>(sk);
          o.step = static_cast<int32_t>(kgt->bank.skills[sk].start_block);
          o.step_timer = 0;
        }
      }
      if (wins[static_cast<size_t>(side)] != last_displayed_wins[static_cast<size_t>(side)]) {
        last_displayed_wins[static_cast<size_t>(side)] = wins[static_cast<size_t>(side)];
        for (size_t r = 0; r < win_mark_objs[static_cast<size_t>(side)].size(); ++r) {
          const int32_t obj_idx = win_mark_objs[static_cast<size_t>(side)][r];
          const uint16_t sk = (static_cast<int32_t>(r) < wins[static_cast<size_t>(side)]) ? bi[55] : bi[56];
          if (obj_idx >= 0 && obj_idx < kMaxObjects && sk < kgt->bank.skills.size()) {
            Object& o = sim.objects[static_cast<size_t>(obj_idx)];
            o.action_id = static_cast<int32_t>(sk);
            o.step = static_cast<int32_t>(kgt->bank.skills[sk].start_block);
            o.step_timer = 0;
          }
        }
      }
    }
  }

  void set_banner(uint16_t kgt_skill) {
    if (!kgt) return;
    if (banner_obj_idx >= 0 && banner_obj_idx < kMaxObjects) {
      sim.objects[static_cast<size_t>(banner_obj_idx)].type = ObjectType::PendingDelete;
      banner_obj_idx = -1;
    }
    if (kgt_skill != 0U) {
      banner_obj_idx = app_detail::spawn_kgt_skill(sim, *kgt, kgt_skill, 102, 0, 0, 0);
    }
  }

  int32_t spawn_kgt_callout(uint16_t kgt_skill) {
    if (!kgt || kgt_skill == 0U || kgt_skill >= kgt->bank.skills.size()) return 0;
    app_detail::spawn_kgt_skill(sim, *kgt, kgt_skill, 101, 0, 0, 0);
    const uint32_t sb = kgt->bank.skills[kgt_skill].start_block;
    if (sb < kgt->bank.blocks.size()) {
      return static_cast<int32_t>(kgt->bank.blocks[sb].u16(1));
    }
    return 0;
  }

  bool start_match(
      int32_t p1_cid,
      int32_t p2_cid,
      int32_t stage_id,
      uint32_t p1_pal,
      uint32_t p2_pal,
      bool p1_cpu,
      bool p2_cpu,
      int32_t rounds_to_win,
      bool reset_wins,
      int32_t ai_level) {
    if (!kgt || kgt->characters.empty() || kgt->stages.empty()) return false;

    p1_cid = std::clamp<int32_t>(p1_cid, 0, static_cast<int32_t>(kgt->characters.size()) - 1);
    p2_cid = std::clamp<int32_t>(p2_cid, 0, static_cast<int32_t>(kgt->characters.size()) - 1);
    stage_id = std::clamp<int32_t>(stage_id, 0, static_cast<int32_t>(kgt->stages.size()) - 1);

    if (reset_wins) {
      wins = {0, 0};
      sim.round_num = 0;
    }

    unload_transient_assets();
    app_detail::clear_scene_objects(sim, true);

    auto load_char = [&](int32_t cid) -> std::unique_ptr<PlayerData> {
      std::string fname = kgt->characters[static_cast<size_t>(cid)] + ".player";
      auto rp = resolver->resolve(fname);
      if (!rp) return nullptr;
      auto pd = AssetLoader::load_player(*rp);
      return pd ? std::make_unique<PlayerData>(std::move(*pd)) : nullptr;
    };

    players[0] = load_char(p1_cid);
    players[1] = load_char(p2_cid);
    const std::string st_name = kgt->stages[static_cast<size_t>(stage_id)] + ".stage";
    if (auto rs = resolver->resolve(st_name)) {
      if (auto sd = AssetLoader::load_stage(*rs)) {
        stage = std::make_unique<StageData>(std::move(*sd));
      }
    }
    if (!players[0] || !players[1] || !stage) return false;

    scene = SessionScene::Match;
    sim.screen_id = (sim.mode == GameMode::ArcadeStory) ? ScreenId::StoryMatch : ScreenId::VsMatch;
    sim.target_rounds = std::max<int32_t>(1, rounds_to_win);
    sim.round_timer_cs = (game_ini.time_limit > 0) ? (game_ini.time_limit * 100 - 1) : -1;
    sim.match_phase = MatchPhase::IntroLocked;
    match_phase_timer = 90;
    pause_cursor = 0;
    result_cursor = 0;
    nav1.reset();
    nav2.reset();

    app_detail::spawn_stage_scene(sim, *stage, audio);
    {
      const int32_t sh_idx = ScriptVM::alloc_object(sim);
      Object& sh = sim.objects[static_cast<size_t>(sh_idx)];
      sh.type = ObjectType::CamFx;
      sh.priority = 13;
      sh.img_id = -2;
    }
    sim.cam_x = 320;
    sim.cam_y = 480;

    auto spawn_fighter = [&](int32_t s, int32_t cid, int32_t x_px, int32_t facing,
                             uint32_t pal, bool cpu_flag) {
      const PlayerData& pd = *players[static_cast<size_t>(s)];
      const int32_t idx = ScriptVM::alloc_object(sim);
      Object& o = sim.objects[static_cast<size_t>(idx)];
      o.type = ObjectType::ScriptActor;
      o.priority = 80;
      o.x = Fixed16_16::from_int(x_px);
      o.y = Fixed16_16{kFloorYNormal};
      o.floor_y = Fixed16_16{kFloorYNormal};
      o.facing = facing;
      o.owner_slot_idx = s;
      o.actor_subtype = ActorSubtype::Fighter;
      o.obj_flags = 0x40000000U | 0x80000000U;
      const uint16_t start_sk =
          (pd.builtin_skills.start != 0U) ? pd.builtin_skills.start : pd.builtin_skills.standing;
      o.combat_flags = (start_sk != pd.builtin_skills.standing) ? 4U : 0U;
      o.action_id = static_cast<int32_t>(start_sk);
      o.step = static_cast<int32_t>(pd.bank.skills[start_sk].start_block);

      PlayerSlot& ps = sim.players[static_cast<size_t>(s)];
      ps.loaded = true;
      ps.char_id = cid;
      ps.main_obj_idx = idx;
      ps.max_hp = std::max<int32_t>(1, static_cast<int32_t>(pd.settings.life_gauge_max));
      ps.hp = ps.max_hp;
      ps.sp_max_bars = static_cast<int32_t>(pd.settings.special_max_stock);
      ps.sp_max_sub = static_cast<int32_t>(pd.settings.special_gauge_max);
      ps.sp_bars = static_cast<int32_t>(pd.settings.start_stock);
      ps.team_mask = 0xffU;
      ps.vulnerable = 1;
      ps.opp_side = facing;
      ps.palette_idx = pal % kMaxPalettes;
      ps.is_cpu = cpu_flag;
      ps.ai_level = ai_level;
    };

    spawn_fighter(0, p1_cid, 440, 0, p1_pal, p1_cpu);
    spawn_fighter(1, p2_cid, 840, 1, p2_pal, p2_cpu);
    const bool is_modeselect = (kgt->characters[static_cast<size_t>(p2_cid)] == "Modeselect");
    if (is_modeselect) {
      sim.match_phase = MatchPhase::FightActive;
      intro_stage = 3;
      match_phase_timer = 0;
    } else {
      spawn_match_hud();
      intro_stage = 0;
      match_phase_timer = kgt ? spawn_kgt_callout(kgt->builtin_skills[13]) : 0;
    }
    ScriptVM::rebuild_render_order(sim);
    return true;
  }

  void start_story_mode(int32_t p1_cid, uint32_t p1_pal) {
    story_char_idx = p1_cid;
    p1_sel_pal = p1_pal;
    story_step = -1;
    story_preserved_p0_hp = 1000;
    story_last_won = true;
    continues_left = 3;
    advance_story_mode();
  }

  void advance_story_mode() {
    if (!kgt || story_char_idx < 0 || story_char_idx >= static_cast<int32_t>(kgt->characters.size())) {
      enter_title_demo();
      return;
    }
    const std::string pfname = kgt->characters[static_cast<size_t>(story_char_idx)] + ".player";
    const auto rp = resolver->resolve(pfname);
    if (!rp) {
      enter_title_demo();
      return;
    }
    auto pdata = AssetLoader::load_player(*rp);
    if (!pdata) {
      enter_title_demo();
      return;
    }

    for (int guard = 0; guard < 200; ++guard) {
      ++story_step;
      if (story_step < 0 || story_step >= 100) {
        enter_title_demo();
        return;
      }
      const StoryEntry& se = pdata->story_entries[static_cast<size_t>(story_step)];
      const uint8_t etype = se.type & 0x0fU;
      if (etype == 0U || etype == 4U) {
        enter_title_demo();
        return;
      }
      if (etype == 2U) {
        const uint8_t d_id = se.payload[0];
        if (d_id != 0U) {
          scene = SessionScene::StoryDemo;
          sim.screen_id = ScreenId::StoryMatch;
          load_and_spawn_demo_1based(d_id);
          return;
        }
      } else if (etype == 1U) {
        const uint8_t stage_one = se.payload[0];
        const uint8_t opp_one = se.payload[27];
        if (stage_one != 0U && opp_one != 0U) {
          sel_stage_idx = static_cast<int32_t>(stage_one - 1U);
          p1_sel_char = story_char_idx;
          p2_sel_char = static_cast<int32_t>(opp_one - 1U);
          const bool opp_is_modeselect = (p2_sel_char == 15);
          start_match(
              p1_sel_char,
              p2_sel_char,
              sel_stage_idx,
              p1_sel_pal,
              opp_is_modeselect ? 0U : ((p1_sel_pal + 1U) % kMaxPalettes),
              false,
              true,
              opp_is_modeselect ? 1 : std::max<int32_t>(1, game_ini.vs_single_play),
              true,
              60);
          return;
        }
      } else if (etype == 3U) {
        const uint8_t cond = se.payload[0];
        bool jump = false;
        if (cond == 0U) jump = true;
        else if (cond == 1U) jump = story_last_won;
        else if (cond == 2U) jump = (story_preserved_p0_hp < static_cast<int32_t>(se.payload[1]));
        else if (cond == 3U) jump = (continues_left == 0);
        if (jump) {
          const int8_t delta = static_cast<int8_t>(se.payload[4]);
          story_step += static_cast<int32_t>(delta) - 1;
        }
      }
    }
    enter_title_demo();
  }

  void sync_continue_cursor_pos() {
    if (!kgt || continue_cursor_obj < 0 || continue_cursor_obj >= kMaxObjects) return;
    const uint16_t pos_skill = (continue_cursor == 0) ? kgt->builtin_skills[82] : kgt->builtin_skills[83];
    const auto p = app_detail::kgt_pos_of(*kgt, pos_skill);
    sim.objects[static_cast<size_t>(continue_cursor_obj)].x = Fixed16_16::from_int(p.x);
    sim.objects[static_cast<size_t>(continue_cursor_obj)].y = Fixed16_16::from_int(p.y);
  }

  void enter_continue_screen() {
    scene = SessionScene::ContinueScreen;
    sim.screen_id = ScreenId::StoryMatch;
    continue_cursor = 0;
    nav1.reset();
    load_and_spawn_demo_1based(kgt ? kgt->screens[4] : 4);
    continue_cursor_obj = -1;
    if (kgt && kgt->builtin_skills[81] != 0U) {
      continue_cursor_obj = app_detail::spawn_kgt_skill(sim, *kgt, kgt->builtin_skills[81], 101, 0, 0, 0);
      sync_continue_cursor_pos();
    }
    ScriptVM::rebuild_render_order(sim);
  }

  void step_demo_scene_actors() {
    ScriptVM::rebuild_render_order(sim);
    const auto order = sim.sorted_render_order;
    const MatchAssets assets = current_assets();
    for (int32_t idx : order) {
      ScriptVM::step_object(sim, idx, assets, &Impl::vm_sound_cb, this);
    }
    ScriptVM::rebuild_render_order(sim);
  }

  void step_tick(uint32_t p1_raw, uint32_t p2_raw) {
    if (!kgt) return;
    const uint32_t n1 = nav1.step(p1_raw);
    const uint32_t n2 = nav2.step(p2_raw);

    switch (scene) {
      case SessionScene::TitleDemo: {
        std::array<uint32_t, kMaxPlayerSlots> ring{};
        ring[0] = p1_raw;
        ring[1] = p2_raw;
        sim.input.push_tick(ring);
        step_demo_scene_actors();
        ++demo_grace;
        const bool skip_edge = (demo_grace > 10 && demo_skippable && ((n1 & kActionButtonMask) != 0U || (n2 & kActionButtonMask) != 0U));
        const bool expired = (demo_timer > 0 && --demo_timer == 0);
        if (skip_edge || expired || (demo_grace > 1400)) {
          enter_main_menu();
        }
        break;
      }

      case SessionScene::MainMenu: {
        std::array<uint32_t, kMaxPlayerSlots> ring{};
        ring[0] = p1_raw;
        ring[1] = p2_raw;
        sim.input.push_tick(ring);
        step_demo_scene_actors();
        const uint32_t nav = n1 | n2;
        if ((nav & (InputBit::Up | InputBit::Back)) != 0U) {
          main_menu_cursor = (main_menu_cursor == 0) ? (static_cast<int32_t>(main_menu_modes.size()) - 1) : (main_menu_cursor - 1);
          sync_main_menu_cursor_pos();
          play_kgt_sfx_safe(0);
        } else if ((nav & (InputBit::Down | InputBit::Forward)) != 0U) {
          main_menu_cursor = (main_menu_cursor + 1) % static_cast<int32_t>(main_menu_modes.size());
          sync_main_menu_cursor_pos();
          play_kgt_sfx_safe(0);
        } else if ((nav & kActionButtonMask) != 0U) {
          play_kgt_sfx_safe(1);
          const int32_t chosen_mode = main_menu_modes[static_cast<size_t>(main_menu_cursor)];
          enter_char_select(static_cast<GameMode>(chosen_mode));
        }
        break;
      }

      case SessionScene::OptionsMenu: {
        std::array<uint32_t, kMaxPlayerSlots> ring{};
        ring[0] = p1_raw;
        ring[1] = p2_raw;
        sim.input.push_tick(ring);
        step_demo_scene_actors();
        if (((n1 | n2) & (InputBit::Pause | InputBit::F)) != 0U) {
          play_kgt_sfx_safe(1);
          enter_main_menu();
        }
        break;
      }

      case SessionScene::StoryDemo: {
        std::array<uint32_t, kMaxPlayerSlots> ring{};
        ring[0] = p1_raw;
        ring[1] = p2_raw;
        sim.input.push_tick(ring);
        step_demo_scene_actors();
        ++demo_grace;
        const bool skip_edge = (demo_grace > 10 && demo_skippable && (((n1 | n2) & kActionButtonMask) != 0U));
        const bool expired = (demo_timer > 0 && --demo_timer == 0);
        if (skip_edge || expired) {
          advance_story_mode();
        }
        break;
      }

      case SessionScene::ContinueScreen: {
        std::array<uint32_t, kMaxPlayerSlots> ring{};
        ring[0] = p1_raw;
        ring[1] = p2_raw;
        sim.input.push_tick(ring);
        step_demo_scene_actors();
        const uint32_t nav = n1 | n2;
        if ((nav & (InputBit::Up | InputBit::Down | InputBit::Back | InputBit::Forward)) != 0U) {
          continue_cursor ^= 1;
          sync_continue_cursor_pos();
          play_kgt_sfx_safe(0);
        } else if ((nav & kActionButtonMask) != 0U) {
          if (continue_cursor == 0 && continues_left > 0) {
            --continues_left;
            --story_step;  // re-run the lost match step
            advance_story_mode();
          } else {
            enter_title_demo();
          }
        }
        break;
      }

      case SessionScene::CharSelect: {
        if (char_confirm_timer > 0) {
          std::array<uint32_t, kMaxPlayerSlots> ring{};
          sim.input.push_tick(ring);
          step_demo_scene_actors();
          if (--char_confirm_timer <= 0) {
            if (sim.mode == GameMode::ArcadeStory) {
              start_story_mode(p1_sel_char, p1_sel_pal);
            } else {
              enter_stage_select();
            }
          }
          return;
        }

        const bool p1_confirming = (!p1_confirmed && (n1 & kActionButtonMask) != 0U);
        const uint32_t active_nav = (n2 != 0U) ? n2 : n1;
        const uint32_t active_raw = (n2 != 0U) ? p2_raw : p1_raw;
        const bool p2_confirming = (p1_confirmed && !p2_confirmed && (active_nav & kActionButtonMask) != 0U);

        if (p1_confirming) {
          p1_sel_pal = horsies ? horsies->match_palette(p1_raw) : 0U;
          sync_char_select_preview(0, p1_sel_char, p1_sel_pal);
        }
        if (p2_confirming) {
          p2_sel_pal = horsies ? horsies->match_palette(active_raw) : 1U;
          sync_char_select_preview(1, p2_sel_char, p2_sel_pal);
        }

        std::array<uint32_t, kMaxPlayerSlots> ring{};
        ring[0] = p1_confirming ? p1_raw : (p1_raw & ~kActionButtonMask);
        ring[1] = p2_confirming ? active_raw : (p2_raw & ~kActionButtonMask);
        sim.input.push_tick(ring);
        step_demo_scene_actors();

        if ((n1 & InputBit::Pause) != 0U && !p1_confirmed) {
          enter_main_menu();
          return;
        }

        const int32_t max_c = std::max<int32_t>(1, playable_char_count);
        const int32_t cols = std::max<int32_t>(1, static_cast<int32_t>(kgt->selection_screen.columns));
        auto move_grid = [&](int32_t& cur, uint32_t mv) {
          if ((mv & InputBit::Back) != 0U) cur = (cur - 1 + max_c) % max_c;
          else if ((mv & InputBit::Forward) != 0U) cur = (cur + 1) % max_c;
          else if ((mv & InputBit::Up) != 0U) cur = (cur - cols + max_c) % max_c;
          else if ((mv & InputBit::Down) != 0U) cur = (cur + cols) % max_c;
        };

        if (!p1_confirmed) {
          const int32_t prev = p1_sel_char;
          move_grid(p1_sel_char, n1);
          if (p1_sel_char != prev) {
            sync_char_cursors();
            sync_char_select_preview(0, p1_sel_char, p1_sel_pal);
            play_kgt_sfx_safe(0);
          }
          if (p1_confirming) {
            p1_confirmed = true;
            play_kgt_sfx_safe(1);
            if (kgt->builtin_skills[86] != 0U && p1_cursor_obj >= 0) {
              Object& o = sim.objects[static_cast<size_t>(p1_cursor_obj)];
              o.action_id = static_cast<int32_t>(kgt->builtin_skills[86]);
              o.step = static_cast<int32_t>(kgt->bank.skills[o.action_id].start_block);
            }
            if (sim.mode == GameMode::ArcadeStory) {
              char_confirm_timer = 100;
              return;
            }
            sync_char_select_preview(1, p2_sel_char, p2_sel_pal);
          }
        } else if (!p2_confirmed) {
          if (n2 != 0U) p2_is_cpu_sel = false;

          if ((active_nav & InputBit::Pause) != 0U) {
            p1_confirmed = false;
            if (kgt->builtin_skills[84] != 0U && p1_cursor_obj >= 0) {
              Object& o = sim.objects[static_cast<size_t>(p1_cursor_obj)];
              o.action_id = static_cast<int32_t>(kgt->builtin_skills[84]);
              o.step = static_cast<int32_t>(kgt->bank.skills[o.action_id].start_block);
            }
            return;
          }
          const int32_t prev = p2_sel_char;
          move_grid(p2_sel_char, active_nav);
          if (p2_sel_char != prev) {
            sync_char_cursors();
            sync_char_select_preview(1, p2_sel_char, p2_sel_pal);
            play_kgt_sfx_safe(0);
          }
          if (p2_confirming) {
            p2_confirmed = true;
            play_kgt_sfx_safe(1);
            if (kgt->builtin_skills[87] != 0U && p2_cursor_obj >= 0) {
              Object& o = sim.objects[static_cast<size_t>(p2_cursor_obj)];
              o.action_id = static_cast<int32_t>(kgt->builtin_skills[87]);
              o.step = static_cast<int32_t>(kgt->bank.skills[o.action_id].start_block);
            }
            char_confirm_timer = 100;
            return;
          }
        }
        break;
      }

      case SessionScene::StageSelect: {
        std::array<uint32_t, kMaxPlayerSlots> ring{};
        ring[0] = p1_raw;
        ring[1] = p2_raw;
        sim.input.push_tick(ring);
        step_demo_scene_actors();

        const int32_t nstages = static_cast<int32_t>(kgt->stages.size());
        if (nstages <= 0) break;
        const uint32_t nav = n1 | n2;
        if ((nav & InputBit::Pause) != 0U) {
          enter_char_select(sim.mode);
          return;
        }
        if ((nav & InputBit::Up) != 0U) {
          sel_stage_idx = (sel_stage_idx - 1 + nstages) % nstages;
          play_kgt_sfx_safe(0);
        } else if ((nav & InputBit::Down) != 0U) {
          sel_stage_idx = (sel_stage_idx + 1) % nstages;
          play_kgt_sfx_safe(0);
        } else if ((nav & InputBit::Back) != 0U) {
          sel_stage_idx = (sel_stage_idx - 5 + nstages * 5) % nstages;
          play_kgt_sfx_safe(0);
        } else if ((nav & InputBit::Forward) != 0U) {
          sel_stage_idx = (sel_stage_idx + 5) % nstages;
          play_kgt_sfx_safe(0);
        } else if ((nav & kActionButtonMask) != 0U) {
          play_kgt_sfx_safe(1);
          start_match(
              p1_sel_char, p2_sel_char, sel_stage_idx, p1_sel_pal, p2_sel_pal,
              false, p2_is_cpu_sel, std::max<int32_t>(1, game_ini.vs_single_play), true, 60);
        }
        break;
      }

      case SessionScene::Match: {
        auto set_match_paused = [&](bool want_pause) {
          if (want_pause == sim.paused) return;
          sim.paused = want_pause;
          if (want_pause) {
            for (int32_t i = 0; i < kMaxObjects; ++i) {
              const Object& o = sim.objects[static_cast<size_t>(i)];
              pre_pause_alive[static_cast<size_t>(i)] =
                  (o.type != ObjectType::Free && o.type != ObjectType::PendingDelete) ? 1U : 0U;
            }
            const int32_t fade_idx = ScriptVM::alloc_object(sim);
            Object& f = sim.objects[static_cast<size_t>(fade_idx)];
            f.type = ObjectType::ScriptActor;
            f.priority = 119;
            f.img_id = -4;
            f.tint_rgba = {0, 0, 0, 16};
            pause_fade_obj = fade_idx;

            if (kgt && kgt->builtin_skills[89] != 0U) {
              pause_menu_obj = app_detail::spawn_kgt_skill(sim, *kgt, kgt->builtin_skills[89], 120, 0, 0, 0);
            }
            ScriptVM::rebuild_render_order(sim);
          } else {
            for (int32_t i = 0; i < kMaxObjects; ++i) {
              Object& o = sim.objects[static_cast<size_t>(i)];
              if (i == pause_fade_obj || i == pause_menu_obj ||
                  (o.type == ObjectType::ScriptActor && o.actor_subtype == ActorSubtype::KgtHud &&
                   pre_pause_alive[static_cast<size_t>(i)] == 0U)) {
                o.type = ObjectType::PendingDelete;
              }
            }
            pre_pause_alive.fill(0);
            pause_fade_obj = -1;
            pause_menu_obj = -1;
            ScriptVM::rebuild_render_order(sim);
          }
        };

        if ((n1 & InputBit::Pause) != 0U || (n2 & InputBit::Pause) != 0U) {
          set_match_paused(!sim.paused);
          pause_cursor = 0;
          play_kgt_sfx_safe(0);
          return;
        }
        if (sim.paused) {
          constexpr uint32_t kAbcMask = InputBit::A | InputBit::B | InputBit::C;
          if (((p1_raw & kAbcMask) == kAbcMask) || ((p2_raw & kAbcMask) == kAbcMask)) {
            set_match_paused(false);
            enter_main_menu();
            return;
          }
          std::array<uint32_t, kMaxPlayerSlots> ring{};
          ring[0] = p1_raw;
          ring[1] = p2_raw;
          sim.input.push_tick(ring);
          const MatchAssets assets = current_assets();
          const auto order = sim.sorted_render_order;
          for (int32_t idx : order) {
            if (idx < 0 || idx >= kMaxObjects) continue;
            const Object& o = sim.objects[static_cast<size_t>(idx)];
            if (o.type == ObjectType::ScriptActor &&
                (o.actor_subtype == ActorSubtype::KgtHud ||
                 o.actor_subtype == ActorSubtype::Demo ||
                 o.actor_subtype == ActorSubtype::Stage)) {
              ScriptVM::step_object(sim, idx, assets, &Impl::vm_sound_cb, this);
            }
          }
          ScriptVM::rebuild_render_order(sim);
          return;
        }

        std::array<uint32_t, kMaxPlayerSlots> tick_in{};
        if (sim.match_phase == MatchPhase::FightActive) {
          const int32_t m0 = sim.players[0].main_obj_idx;
          const int32_t m1 = sim.players[1].main_obj_idx;
          const bool f0_left = (m0 >= 0 && m0 < kMaxObjects) && (sim.objects[static_cast<size_t>(m0)].facing != 0);
          const bool f1_left = (m1 >= 0 && m1 < kMaxObjects) && (sim.objects[static_cast<size_t>(m1)].facing != 0);
          tick_in[0] = sim.players[0].is_cpu ? 0U : normalize_input_for_facing(p1_raw, f0_left);
          tick_in[1] = sim.players[1].is_cpu ? 0U : normalize_input_for_facing(p2_raw, f1_left);
        }
        sim.input.push_tick(tick_in);

        const MatchAssets assets = current_assets();
        CombatEngine::step_logic_tick(sim, assets, &Impl::vm_sound_cb, this);
        sync_hud_dynamic_elements();

        if (sim.match_phase == MatchPhase::IntroLocked) {
          if (match_phase_timer > 0) {
            --match_phase_timer;
          }
          while (match_phase_timer <= 0) {
            if (intro_stage == 0) {
              intro_stage = 1;
              const size_t round_bi = static_cast<size_t>(std::min<int32_t>(15 + sim.round_num, 24));
              match_phase_timer = kgt ? spawn_kgt_callout(kgt->builtin_skills[round_bi]) : 0;
            } else if (intro_stage == 1) {
              intro_stage = 2;
              match_phase_timer = kgt ? spawn_kgt_callout(kgt->builtin_skills[25]) : 0;
            } else {
              intro_stage = 3;
              sim.match_phase = MatchPhase::FightActive;
              break;
            }
          }
        } else if (sim.match_phase == MatchPhase::FightActive) {
          const bool is_modeselect =
              kgt && sim.players[1].char_id >= 0 &&
              sim.players[1].char_id < static_cast<int32_t>(kgt->characters.size()) &&
              kgt->characters[static_cast<size_t>(sim.players[1].char_id)] == "Modeselect";
          const bool p0_ko = sim.players[0].hp <= 0;
          const bool p1_ko = sim.players[1].hp <= 0;
          const bool time_up = (sim.round_timer_cs == 0);
          if (is_modeselect && (p0_ko || p1_ko)) {
            play_kgt_sfx_safe(1);
            advance_story_mode();
            return;
          }
          if (p0_ko || p1_ko || time_up) {
            sim.match_phase = MatchPhase::RoundOver;
            round_winner_side = -1;
            if (p0_ko && p1_ko) {
              wins[0] += 1;
              wins[1] += 1;
              sim.players[0].round_end_pose = 2;
              sim.players[1].round_end_pose = 2;
              match_phase_timer = kgt ? spawn_kgt_callout(kgt->builtin_skills[33]) : 0;  // Double KO
              if (match_phase_timer <= 0) match_phase_timer = 150;
              round_over_stage = 2;
            } else if (p1_ko || (!p0_ko && time_up && sim.players[0].hp > sim.players[1].hp)) {
              round_winner_side = 0;
              wins[0] += 1;
              sim.players[0].round_end_pose = 1;
              sim.players[1].round_end_pose = time_up ? 3 : 2;
              if (p1_ko) {
                match_phase_timer = kgt ? spawn_kgt_callout(kgt->builtin_skills[26]) : 0;  // KO
                if (match_phase_timer <= 0) match_phase_timer = 100;
                round_over_stage = 0;
              } else {
                const uint16_t win_sk = kgt->builtin_skills[(sim.mode == GameMode::ArcadeStory) ? 28 : 30];
                match_phase_timer = kgt ? spawn_kgt_callout(win_sk) : 0;
                if (match_phase_timer <= 0) match_phase_timer = 180;
                round_over_stage = 1;
              }
            } else if (p0_ko || (time_up && sim.players[1].hp > sim.players[0].hp)) {
              round_winner_side = 1;
              wins[1] += 1;
              sim.players[0].round_end_pose = time_up ? 3 : 2;
              sim.players[1].round_end_pose = 1;
              if (p0_ko) {
                match_phase_timer = kgt ? spawn_kgt_callout(kgt->builtin_skills[26]) : 0;  // KO
                if (match_phase_timer <= 0) match_phase_timer = 100;
                round_over_stage = 0;
              } else {
                const uint16_t win_sk = kgt->builtin_skills[(sim.mode == GameMode::ArcadeStory) ? 29 : 31];
                match_phase_timer = kgt ? spawn_kgt_callout(win_sk) : 0;
                if (match_phase_timer <= 0) match_phase_timer = 180;
                round_over_stage = 1;
              }
            } else {
              sim.players[0].round_end_pose = 3;
              sim.players[1].round_end_pose = 3;
              match_phase_timer = kgt ? spawn_kgt_callout(kgt->builtin_skills[32]) : 0;  // Draw
              if (match_phase_timer <= 0) match_phase_timer = 150;
              round_over_stage = 2;
            }
            sync_hud_dynamic_elements();
          }
        } else if (sim.match_phase == MatchPhase::RoundOver) {
          if (match_phase_timer > 0) {
            --match_phase_timer;
          }
          bool advance_round_now = false;
          while (match_phase_timer <= 0) {
            if (round_over_stage == 0 && round_winner_side >= 0) {
              round_over_stage = 1;
              const size_t win_bi = (sim.mode == GameMode::ArcadeStory)
                                        ? (round_winner_side == 0 ? 28U : 29U)
                                        : (round_winner_side == 0 ? 30U : 31U);
              match_phase_timer = kgt ? spawn_kgt_callout(kgt->builtin_skills[win_bi]) : 0;
              if (match_phase_timer <= 0) match_phase_timer = 180;
            } else if (round_over_stage == 1) {
              round_over_stage = 2;
              if (round_winner_side >= 0 &&
                  sim.players[static_cast<size_t>(round_winner_side)].hp >=
                      sim.players[static_cast<size_t>(round_winner_side)].max_hp) {
                match_phase_timer = kgt ? spawn_kgt_callout(kgt->builtin_skills[27]) : 0;  // Perfect
              }
            } else if (round_over_stage == 2) {
              round_over_stage = 3;
              match_phase_timer = kgt ? spawn_kgt_callout(kgt->builtin_skills[14]) : 0;  // Round end transition
            } else {
              advance_round_now = true;
              break;
            }
          }
          if (advance_round_now) {
            set_banner(0U);
            if (wins[0] >= sim.target_rounds || wins[1] >= sim.target_rounds) {
              story_preserved_p0_hp = sim.players[0].hp;
              if (sim.mode == GameMode::ArcadeStory) {
                story_last_won = (wins[0] >= sim.target_rounds);
                if (story_last_won || p2_sel_char == 15) {
                  advance_story_mode();
                } else {
                  enter_continue_screen();
                }
              } else if (opts.cpu_vs_cpu) {
                start_match(
                    p1_sel_char, p2_sel_char, sel_stage_idx, p1_sel_pal, p2_sel_pal,
                    opts.cpu_vs_cpu, true, sim.target_rounds, true, 60);
              } else {
                scene = SessionScene::MatchResultMenu;
                result_cursor = 0;
                nav1.reset();
                nav2.reset();
              }
            } else {
              sim.round_num += 1;
              start_match(
                  p1_sel_char, p2_sel_char, sel_stage_idx, p1_sel_pal, p2_sel_pal,
                  sim.players[0].is_cpu, sim.players[1].is_cpu, sim.target_rounds, false, 60);
            }
          }
        }
        break;
      }

      case SessionScene::MatchResultMenu: {
        const uint32_t nav = n1 | n2;
        if ((nav & InputBit::Up) != 0U) result_cursor = (result_cursor + 2) % 3;
        else if ((nav & InputBit::Down) != 0U) result_cursor = (result_cursor + 1) % 3;
        else if ((nav & kActionButtonMask) != 0U) {
          if (result_cursor == 0) {
            start_match(
                p1_sel_char, p2_sel_char, sel_stage_idx, p1_sel_pal, p2_sel_pal,
                opts.cpu_vs_cpu, p2_is_cpu_sel, sim.target_rounds, true, 60);
          } else if (result_cursor == 1) {
            enter_char_select(GameMode::VsSingle);
          } else {
            enter_main_menu();
          }
        }
        break;
      }
    }
  }

  void draw_overlays(Framebuffer555& fb) {
    if (!kgt || !font.is_loaded()) return;
    const uint16_t kWhite = pack_rgb555(31, 31, 31);
    const uint16_t kYellow = pack_rgb555(31, 29, 8);
    const uint16_t kCyan = pack_rgb555(10, 29, 31);
    const uint16_t kPanelBg = pack_rgb555(2, 3, 7);

    if (scene == SessionScene::StageSelect) {
      fill_solid_555(fb, 120, 88, 400, 300, kPanelBg, true);
      draw_rect_outline_555(fb, 120, 88, 400, 300, kYellow);
      font.draw_text_utf8(fb, 225, 114, "SELECT STAGE", 20, kYellow);
      const int32_t nstages = static_cast<int32_t>(kgt->stages.size());
      const int32_t start = std::clamp<int32_t>(sel_stage_idx - 4, 0, std::max<int32_t>(0, nstages - 9));
      for (int32_t row = 0; row < 9 && (start + row) < nstages; ++row) {
        const int32_t idx = start + row;
        const bool sel = (idx == sel_stage_idx);
        const int32_t ry = 132 + row * 24;
        if (sel) fill_solid_555(fb, 134, ry, 372, 22, pack_rgb555(6, 12, 20), false);
        char line[128];
        std::snprintf(line, sizeof(line), "%s%2d. %s", sel ? "> " : "  ", idx + 1,
                      prettify_name(kgt->stages[static_cast<size_t>(idx)]).c_str());
        font.draw_text_utf8(fb, 144, ry + 17, line, 15, sel ? kYellow : kWhite);
      }
      font.draw_text_utf8(fb, 155, 372, "A-F: START MATCH   START: BACK", 13, kCyan);
    } else if (scene == SessionScene::MatchResultMenu) {
      fill_solid_555(fb, 190, 150, 260, 150, kPanelBg, true);
      draw_rect_outline_555(fb, 190, 150, 260, 150, kYellow);
      font.draw_text_utf8(fb, 242, 180, wins[0] > wins[1] ? "1P WINS MATCH" : "2P WINS MATCH", 18, kYellow);
      const std::array<const char*, 3> items = {"Rematch", "Character Select", "Main Menu"};
      for (int32_t i = 0; i < 3; ++i) {
        const std::string line = std::string(i == result_cursor ? "> " : "  ") + items[static_cast<size_t>(i)];
        font.draw_text_utf8(fb, 224, 214 + i * 28, line, 16, i == result_cursor ? kYellow : kWhite);
      }
    }
  }
};

GameSession::GameSession() : impl_(std::make_unique<Impl>()) {}
GameSession::~GameSession() { shutdown(); }

bool GameSession::init(const AppLaunchOptions& opts, IAudioMixer* audio) {
  shutdown();
  impl_->opts = opts;
  impl_->audio = audio;
  impl_->resolver = std::make_unique<PathResolver>(opts.data_dir);

  if (auto gi = impl_->resolver->resolve("game.ini")) {
    impl_->game_ini = AssetLoader::load_game_ini(*gi);
  }
  if (auto hi = impl_->resolver->resolve("Horsies.ini")) {
    impl_->horsies_ini = AssetLoader::load_horsies_ini(*hi);
  }
  impl_->horsies = std::make_unique<HorsiesPaletteMatcher>(impl_->horsies_ini);

  const auto kgt_path = impl_->resolver->resolve("Power Root 3-0.KGT");
  if (!kgt_path) return false;
  auto loaded_kgt = AssetLoader::load_kgt(*kgt_path);
  if (!loaded_kgt) return false;
  impl_->kgt = std::make_unique<KgtData>(std::move(*loaded_kgt));

  if (!opts.font_path.empty()) {
    impl_->font.load_ttf(opts.font_path);
  } else if (auto fp = impl_->resolver->resolve("BIZUDGothic-Regular.ttf")) {
    impl_->font.load_ttf(*fp);
  }

  // Last slot in KGT character list ("Modeselect") is Story Mode's internal selector
  const int32_t nchars = static_cast<int32_t>(impl_->kgt->characters.size());
  impl_->playable_char_count = (nchars > 1 && impl_->kgt->characters.back() == "Modeselect")
                                   ? (nchars - 1)
                                   : nchars;
  impl_->sim.speed = GameSpeedParams::from_speed(impl_->game_ini.game_speed);
  impl_->sel_stage_idx = std::max<int32_t>(0, impl_->game_ini.stage_nb);
  impl_->p1_sel_char = opts.p1_char;
  impl_->p2_sel_char = opts.p2_char;
  impl_->p1_sel_pal = static_cast<uint32_t>(std::max(0, opts.p1_palette)) % kMaxPalettes;
  impl_->p2_sel_pal = static_cast<uint32_t>(std::max(0, opts.p2_palette)) % kMaxPalettes;

  if (opts.quick_match) {
    impl_->sim.mode = GameMode::VsSingle;
    impl_->sel_stage_idx = opts.stage_idx;
    return impl_->start_match(
        opts.p1_char,
        opts.p2_char,
        opts.stage_idx,
        impl_->p1_sel_pal,
        impl_->p2_sel_pal,
        opts.cpu_vs_cpu,
        opts.cpu_vs_cpu,
        std::max<int32_t>(1, impl_->game_ini.vs_single_play),
        true,
        60);
  }

  impl_->enter_title_demo();
  return true;
}

void GameSession::shutdown() {
  if (!impl_) return;
  if (impl_->audio) {
    impl_->audio->stop_all();
  }
  impl_->unload_transient_assets();
  impl_->kgt.reset();
  impl_->horsies.reset();
  impl_->resolver.reset();
  impl_->audio = nullptr;
}

void GameSession::step_tick(uint32_t p1_raw_input, uint32_t p2_raw_input) {
  if (!impl_) return;
  impl_->step_tick(p1_raw_input, p2_raw_input);
}

void GameSession::render(Framebuffer555& fb) {
  if (!impl_ || !impl_->kgt) {
    fb.clear(0);
    return;
  }
  impl_->renderer.render_frame(impl_->sim, impl_->current_assets(), impl_->sprite_cache, fb);
  impl_->draw_overlays(fb);
}

bool GameSession::should_quit() const {
  return impl_ ? impl_->quit_requested : true;
}

ScreenId GameSession::current_screen() const {
  return impl_ ? impl_->sim.screen_id : ScreenId::TitleDemo;
}

std::string GameSession::status_line() const {
  if (!impl_) return "uninitialized";
  const char* sc = "Title";
  switch (impl_->scene) {
    case SessionScene::TitleDemo: sc = "TitleDemo"; break;
    case SessionScene::MainMenu: sc = "MainMenu"; break;
    case SessionScene::CharSelect: sc = "CharSelect"; break;
    case SessionScene::StageSelect: sc = "StageSelect"; break;
    case SessionScene::OptionsMenu: sc = "OptionsMenu"; break;
    case SessionScene::StoryDemo: sc = "StoryDemo"; break;
    case SessionScene::Match: sc = "Match"; break;
    case SessionScene::ContinueScreen: sc = "Continue"; break;
    case SessionScene::MatchResultMenu: sc = "MatchResult"; break;
  }
  char buf[256];
  if (impl_->scene == SessionScene::Match && impl_->kgt && impl_->players[0] && impl_->players[1]) {
    const std::string& p1n = impl_->kgt->characters[static_cast<size_t>(
        std::clamp<int32_t>(impl_->sim.players[0].char_id, 0,
                            static_cast<int32_t>(impl_->kgt->characters.size()) - 1))];
    const std::string& p2n = impl_->kgt->characters[static_cast<size_t>(
        std::clamp<int32_t>(impl_->sim.players[1].char_id, 0,
                            static_cast<int32_t>(impl_->kgt->characters.size()) - 1))];
    const std::string& stn = impl_->kgt->stages[static_cast<size_t>(
        std::clamp<int32_t>(impl_->sel_stage_idx, 0,
                            static_cast<int32_t>(impl_->kgt->stages.size()) - 1))];
    std::snprintf(buf, sizeof(buf), "%s | %s vs %s @ %s | HP %d/%d | t=%llu",
                  sc, p1n.c_str(), p2n.c_str(), stn.c_str(),
                  impl_->sim.players[0].hp, impl_->sim.players[1].hp,
                  static_cast<unsigned long long>(impl_->sim.tick_count));
  } else {
    std::snprintf(buf, sizeof(buf), "%s | tick=%llu cache=%zuKB",
                  sc, static_cast<unsigned long long>(impl_->sim.tick_count),
                  impl_->sprite_cache.bytes_used() / 1024U);
  }
  return buf;
}

}  // namespace fm2k
