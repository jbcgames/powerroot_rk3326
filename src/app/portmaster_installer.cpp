#include <sys/stat.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

constexpr const char* kLauncherSh = R"FM2K_SH(#!/bin/bash

XDG_DATA_HOME=${XDG_DATA_HOME:-$HOME/.local/share}

if [ -d "/opt/system/Tools/PortMaster/" ]; then
  controlfolder="/opt/system/Tools/PortMaster"
elif [ -d "/opt/tools/PortMaster/" ]; then
  controlfolder="/opt/tools/PortMaster"
elif [ -d "$XDG_DATA_HOME/PortMaster/" ]; then
  controlfolder="$XDG_DATA_HOME/PortMaster"
else
  controlfolder="/roms/ports/PortMaster"
fi

if [ -f "$controlfolder/control.txt" ]; then
  source "$controlfolder/control.txt"
  [ -f "${controlfolder}/mod_${CFW_NAME}.txt" ] && source "${controlfolder}/mod_${CFW_NAME}.txt"
  get_controls
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ -n "$directory" ] && [ -d "/$directory/ports/powerroot3" ]; then
  GAMEDIR="/$directory/ports/powerroot3"
else
  GAMEDIR="$SCRIPT_DIR/powerroot3"
fi

CONFDIR="$GAMEDIR/conf"
mkdir -p "$CONFDIR"
cd "$GAMEDIR" || exit 1

> "$GAMEDIR/log.txt" && exec > >(tee "$GAMEDIR/log.txt") 2>&1

[ -n "$sdl_controllerconfig" ] && export SDL_GAMECONTROLLERCONFIG="$sdl_controllerconfig"
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-kmsdrm}"
export XDG_CONFIG_HOME="$CONFDIR"
export XDG_DATA_HOME="$CONFDIR"

if [ -f "/usr/lib/aarch64-linux-gnu/libEGL.so" ]; then
  export SDL_VIDEO_EGL_DRIVER="${SDL_VIDEO_EGL_DRIVER:-/usr/lib/aarch64-linux-gnu/libEGL.so}"
  export SDL_VIDEO_GL_DRIVER="${SDL_VIDEO_GL_DRIVER:-/usr/lib/aarch64-linux-gnu/libGLESv2.so}"
fi

if [ -d "$GAMEDIR/libs" ]; then
  export LD_LIBRARY_PATH="$GAMEDIR/libs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi

chmod +x "$GAMEDIR/powerroot3" 2>/dev/null || true

if [ ! -d "$GAMEDIR/data" ]; then
  echo "ERROR: No se encontro la carpeta de datos del juego en $GAMEDIR/data"
  sleep 3
  exit 1
fi

ARGS=(--data "$GAMEDIR/data")
if [ -f "$GAMEDIR/BIZUDGothic-Regular.ttf" ]; then
  ARGS+=(--font "$GAMEDIR/BIZUDGothic-Regular.ttf")
fi

if command -v pm_platform_helper >/dev/null 2>&1; then
  pm_platform_helper "$GAMEDIR/powerroot3"
fi

"$GAMEDIR/powerroot3" "${ARGS[@]}"
EXIT_CODE=$?

if command -v pm_finish >/dev/null 2>&1; then
  pm_finish
else
  [ -n "$ESUDO" ] && $ESUDO systemctl restart oga_events &
  printf "\033c" > /dev/tty0 2>/dev/null || true
fi

exit $EXIT_CODE
)FM2K_SH";

constexpr const char* kPortJson = R"FM2K_JSON({
  "version": 3,
  "name": "powerroot3.zip",
  "items": [
    "Power Root 3-0.sh",
    "powerroot3"
  ],
  "items_opt": [],
  "attr": {
    "title": "Power Root 3-0",
    "porter": [
      "RK3326 Port"
    ],
    "desc": "Native C++20/SDL2/GLES2 port of 2D Fighter Maker 2nd (Power Root 3-0) for RK3326 handhelds.",
    "desc_md": null,
    "inst": "Copy the original game data files (.kgt, .player, .stage, BGM) into ports/powerroot3/data/.",
    "inst_md": null,
    "genres": [
      "fighting"
    ],
    "image": null,
    "rtr": false,
    "exp": false,
    "runtime": null,
    "reqs": [],
    "arch": [
      "aarch64"
    ]
  }
}
)FM2K_JSON";

bool write_text_file(const fs::path& p, const char* content, mode_t mode) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  if (!out) {
    std::fprintf(stderr, "ERROR: cannot write %s\n", p.c_str());
    return false;
  }
  out << content;
  out.close();
  chmod(p.c_str(), mode);
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  fs::path ports_dir;
  if (argc > 1) {
    ports_dir = argv[1];
  } else if (fs::is_directory("/roms2/ports/powerroot3")) {
    ports_dir = "/roms2/ports";
  } else if (fs::is_directory("/roms/ports")) {
    ports_dir = "/roms/ports";
  } else if (fs::is_directory("/roms2/ports")) {
    ports_dir = "/roms2/ports";
  } else {
    std::fprintf(stderr, "ERROR: neither /roms/ports nor /roms2/ports exists.\n");
    return 1;
  }

  const fs::path game_dir = ports_dir / "powerroot3";
  const fs::path conf_dir = game_dir / "conf";
  const fs::path launcher_path = ports_dir / "Power Root 3-0.sh";
  const fs::path json_path = game_dir / "port.json";
  const fs::path bin_src = "/tmp/rk3326_lab/powerroot3";
  const fs::path bin_dst = game_dir / "powerroot3";

  std::error_code ec;
  fs::create_directories(conf_dir, ec);
  if (ec) {
    std::fprintf(stderr, "ERROR: create_directories(%s): %s\n", conf_dir.c_str(), ec.message().c_str());
    return 1;
  }

  if (!write_text_file(launcher_path, kLauncherSh, 0755)) return 1;
  if (!write_text_file(json_path, kPortJson, 0644)) return 1;

  if (fs::is_regular_file(bin_src, ec)) {
    fs::copy_file(bin_src, bin_dst, fs::copy_options::overwrite_existing, ec);
    if (ec) {
      std::fprintf(stderr, "ERROR: copy_file(%s -> %s): %s\n", bin_src.c_str(), bin_dst.c_str(), ec.message().c_str());
      return 1;
    }
    chmod(bin_dst.c_str(), 0755);
  } else {
    std::fprintf(stderr, "WARN: %s not found; binary not copied.\n", bin_src.c_str());
  }

  const bool has_data = fs::is_directory(game_dir / "data", ec);
  const bool has_font = fs::is_regular_file(game_dir / "BIZUDGothic-Regular.ttf", ec);
  const auto bin_size = fs::is_regular_file(bin_dst, ec) ? fs::file_size(bin_dst, ec) : 0;

  std::printf("PORTMASTER_INSTALL_OK\n");
  std::printf("  ports_dir : %s\n", ports_dir.c_str());
  std::printf("  launcher  : %s\n", launcher_path.c_str());
  std::printf("  binary    : %s (%llu bytes)\n", bin_dst.c_str(), static_cast<unsigned long long>(bin_size));
  std::printf("  port_json : %s\n", json_path.c_str());
  std::printf("  data_dir  : %s (%s)\n", (game_dir / "data").c_str(), has_data ? "FOUND" : "MISSING");
  std::printf("  font_file : %s (%s)\n", (game_dir / "BIZUDGothic-Regular.ttf").c_str(), has_font ? "FOUND" : "OPTIONAL_NOT_PRESENT");
  return 0;
}
