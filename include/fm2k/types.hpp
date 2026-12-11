#pragma once

#include <compare>
#include <cstdint>

namespace fm2k {

inline constexpr int32_t kCanvasWidth = 640;
inline constexpr int32_t kCanvasHeight = 480;
inline constexpr int32_t kCanvasPixels = kCanvasWidth * kCanvasHeight;

inline constexpr uint32_t kLogicTickMs = 10;          // 100 Hz logic clock (0x0041e2f0)
inline constexpr int32_t kMaxLogicTicksPerFrame = 9;  // frameskip cap < 10
inline constexpr int32_t kWarmupTicks = 8;

inline constexpr int32_t kMaxObjects = 1024;
inline constexpr int32_t kNumBuckets = 128;
inline constexpr int32_t kMaxPlayerSlots = 8;
inline constexpr int32_t kNumVars = 16;
inline constexpr int32_t kInputRingSize = 1024;
inline constexpr int32_t kMaxScriptStepsPerTick = 300;  // 0x12c
inline constexpr int32_t kMaxAfterimages = 100;         // 1-based slots 1..100
inline constexpr int32_t kMaxBoxesPerObject = 20;
inline constexpr int32_t kMaxSubObjects = 10;
inline constexpr int32_t kMaxPalettes = 8;              // Horsies.dll 8-palette support
inline constexpr int32_t kPaletteColors = 256;

inline constexpr int32_t kWorldMinX = 50 << 16;         // 0x00320000
inline constexpr int32_t kWorldMaxX = 1230 << 16;       // 0x04ce0000
inline constexpr int32_t kFloorYNormal = 920 << 16;     // 0x03980000
inline constexpr int32_t kFloorYTeam = 850 << 16;       // 0x03520000

struct Fixed16_16 {
  int32_t raw = 0;

  constexpr Fixed16_16() = default;
  explicit constexpr Fixed16_16(int32_t raw_value) : raw(raw_value) {}

  static constexpr Fixed16_16 from_int(int32_t px) {
    return Fixed16_16{static_cast<int32_t>(static_cast<uint32_t>(px) << 16)};
  }

  constexpr int32_t to_int() const { return raw >> 16; }

  constexpr Fixed16_16 operator+(Fixed16_16 rhs) const { return Fixed16_16{raw + rhs.raw}; }
  constexpr Fixed16_16 operator-(Fixed16_16 rhs) const { return Fixed16_16{raw - rhs.raw}; }
  constexpr Fixed16_16& operator+=(Fixed16_16 rhs) { raw += rhs.raw; return *this; }
  constexpr Fixed16_16& operator-=(Fixed16_16 rhs) { raw -= rhs.raw; return *this; }
  constexpr auto operator<=>(const Fixed16_16&) const = default;
};

struct Vec2i {
  int32_t x = 0;
  int32_t y = 0;
  constexpr bool operator==(const Vec2i&) const = default;
};

struct Rect {
  int32_t x = 0;
  int32_t y = 0;
  int32_t w = 0;
  int32_t h = 0;
  constexpr bool operator==(const Rect&) const = default;
};

struct GameSpeedParams {
  int32_t game_speed = 7;   // Sample Game/game.ini GameSpeed=7
  int32_t speed_pct = 85;   // DAT_00445704
  int32_t vel_scale = 771;  // DAT_00541f78 = 0x10000 / speed_pct
  int32_t accel_scale = 544;// DAT_00445700 = 0x3c0000 / (speed_pct * speed_pct)

  static constexpr GameSpeedParams from_speed(int32_t gs) {
    const int32_t clamped = (gs < 1) ? 1 : (gs > 20 ? 20 : gs);
    const int32_t pct = (clamped < 11) ? (clamped * 5 + 50) : (clamped * 10);
    return GameSpeedParams{
        clamped,
        pct,
        static_cast<int32_t>(0x10000LL / pct),
        static_cast<int32_t>(0x3c0000LL / (static_cast<int64_t>(pct) * pct)),
    };
  }
};

enum class GameMode : int32_t {
  ArcadeStory = 0,
  VsSingle = 1,
  VsTeam = 2,
};

enum class ScreenId : int32_t {
  TitleDemo = 1000,
  CharSelect = 2000,
  VsMatch = 3000,
  StoryMatch = 4000,
};

enum class MatchPhase : int32_t {
  IntroLocked = 0,
  FightActive = 1,
  RoundOver = 2,
};

}  // namespace fm2k
