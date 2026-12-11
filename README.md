# Power Root 3-0 — Port nativo para RK3326 (R36S)

Port nativo en **C++20 / SDL2 / OpenGL ES 2.0 (KMSDRM)** del motor **2D Fighter Maker 2nd** (*Power Root 3-0*) optimizado para consolas portátiles basadas en **Rockchip RK3326** (`aarch64`, Linux 4.4+, ArkOS / PortMaster).

> **Nota:** Este repositorio contiene únicamente el código fuente del motor nativo, pruebas unitarias y empaquetado para PortMaster. No incluye archivos propietarios del juego original (`.kgt`, `.player`, `.stage`, `.demo`, BGM).

## Estructura del proyecto

- `include/fm2k/` — Cabeceras públicas de los subsistemas (`core`, `formats`, `input`, `vm`, `combat`, `render`, `audio`, `parity`).
- `src/core/` — Lector binario, CRC32, RNG, Shift-JIS y resolución de rutas.
- `src/formats/` — Cargador de `.kgt`, `.player`, `.stage`, `.demo`, RLE y caché de sprites.
- `src/input/` — Ring buffer de entradas, reconocedor de comandos y soporte de paletas.
- `src/vm/` — Máquina virtual de scripts FM2K (opcodes de combate, agarres, cámaras, efectos y sonido).
- `src/combat/` — Física, hitboxes/hurtboxes, pushbox, cámara, IA y transiciones de estado.
- `src/render/` — Rasterizador 16-bit por software + presentador GLES2/KMSDRM (`Gles2Presenter`).
- `src/audio/` — Mezclador PCM por software con streaming WAV sin consumo excesivo de RAM (`BgmStreamer`) y salida SDL2.
- `src/app/` — Sesión de juego (`GameSession`), runner de demos/escenarios, binario `powerroot3` e instalador `portmaster_installer`.
- `portmaster/` — Script de lanzamiento `Power Root 3-0.sh` y metadatos `port.json` para PortMaster/ArkOS.
- `tests/` — Pruebas unitarias e integración (`test_core`, `test_formats`, `test_input`, `test_vm_combat`, `test_render`, `test_audio`, `test_app_flow`, `test_parity`).
- `cmake/` — Toolchain de compilación cruzada para `aarch64-linux-gnu` (Cortex-A35).

## Compilación cruzada (RK3326 / aarch64)

```bash
cmake -S . -B build   -DCMAKE_TOOLCHAIN_FILE=cmake/rk3326-toolchain.cmake   -DFM2K_TARGET_RK3326=ON   -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

El binario principal se genera en `build/src/app/powerroot3`.

## Instalación en R36S (PortMaster / ArkOS)

1. Copia `portmaster/Power Root 3-0.sh` a `/roms/ports/` (con permisos `0755` y saltos de línea LF).
2. Copia `build/src/app/powerroot3` y `portmaster/powerroot3/port.json` a `/roms/ports/powerroot3/`.
3. Copia los datos del juego original (`.kgt`, `.player`, `.stage`, `.demo`, BGM) dentro de `/roms/ports/powerroot3/data/`.
4. *(Opcional)* Coloca `BIZUDGothic-Regular.ttf` en `/roms/ports/powerroot3/` si deseas usar `--show-fps`.

## Controles por defecto (Gamepad)

| Control | Acción |
| --- | --- |
| D-Pad / Stick Izq | Movimiento |
| A / B / X / Y | Botones A / B / C / D |
| L1 / R1 | Botones E / F |
| Start | Pausa |
| Start + Select | Salir del juego |
