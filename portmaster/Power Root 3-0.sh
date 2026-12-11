#!/bin/bash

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
