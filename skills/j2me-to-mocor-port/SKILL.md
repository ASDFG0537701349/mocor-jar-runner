---
name: j2me-to-mocor-port
description: >-
  End-to-end pipeline to import a J2ME (.jar) mobile game, reverse-engineer its
  bytecode and binary assets with REA (jadx + custom unpackers), and port it 1:1
  into a native ARM Thumb-2 C application integrated into a Unisoc UMS9117 /
  Mocor RTOS 240x320 firmware (.pac) with original sprites, maps, fonts, splash,
  MIDI audio, host visual verification, and Unicorn ARM emulation. Use whenever
  the user wants to port a Nokia/J2ME .jar game or app natively onto the device.
---

# J2ME (.jar) to Mocor RTOS Native C 1:1 Porting Skill

Use this 7-phase workflow whenever porting a Nokia/J2ME `.jar` game natively to Unisoc UMS9117 / Mocor RTOS (240×320, Cortex-A7 Thumb-2) so the result looks, sounds, and plays 1:1 like the original feature-phone release while obeying every firmware safety invariant.

---

## Phase 1: JAR Intake & REA (Decompilation + Asset Inventory)

1. **Create an isolated scratch/app directory** (`apps/<app_name>/` + `E_<AppName>/` for SD card assets).
2. **Inspect the JAR archive**:
   ```bash
   unzip -l <game>.jar
   unzip -p <game>.jar META-INF/MANIFEST.MF
   ```
   Record the `MIDlet-1` entry class, target resolution (`240x320`), and all non-`.class` resource files.
3. **Decompile bytecode with `jadx`** (or `cfr`/`procyon`):
   ```bash
   jadx -d scratch/<app_name>/decompiled <game>.jar
   ```
4. **Copy all original runtime assets** (`.f`, `.bin`, `.out`, `.mid`, `.png`, `lang*`, `mc`, etc.) into `apps/<app_name>/E_<AppName>/` — never embed large assets into firmware caves; load them at runtime from `E:\<AppName>\` via SFS.

---

## Phase 2: Binary Format Reverse Engineering & Visual Asset Catalog

Before writing gameplay code, reverse-engineer every binary format from the decompiled Java:

1. **Sprites & Animations** (e.g. Gameloft `BSprite` `0x03DF` `.f` packs, or PNG sprite sheets):
   - Port the exact sprite decoder (`bsprite.c` / decoder) in portable C with **byte-only unaligned reads** (no direct `*(uint16_t*)` / `*(uint32_t*)` casts — Cortex-A7 `SCTLR.A = 1` traps unaligned loads).
   - Write a small host dumper (`dump_catalog.c`) to render every pack/entry/frame/module to PPM -> PNG (`Pillow`), then **visually inspect every PNG** to build an exact sprite/frame/font index table.
2. **Painted Bitmap Fonts**:
   - Locate the game's glyph sheet (e.g. `ui.f[1]` + `mc` char map) and visually dump its modules so `draw_gfont()` renders authentic painted letters and digits with exact per-glyph advance widths.
3. **Compressed PNG Splashes / Layered Backgrounds**:
   - If the JAR uses PNG splash screens with alpha over a background gradient (e.g. `spl.f[0]` over `spl.f[1]`), pre-composite them offline into a compact 8-bit paletted `.raw` (`256×4` ARGB palette + `240×320` indices = `77,824 B`) inside `E_<AppName>/`. Load on splash, free immediately on entering Title (zero runtime RAM cost during gameplay).
4. **Levels, Overworld Maps & Strings**:
   - Locate the exact stage loader (`w*.bin`), overworld graph parser (`map_*.out`: `(gx, gy)` nodes + neighbor edges), and string table (`lang.f` / `tipst.f`) in the decompiled Java and verify 100% byte-exact parsing in Python.
5. **Audio (`snd.f` / `.mid`)**:
   - Identify Standard MIDI (`MThd`) tracks: separate short SFX jingles from looping BGM tracks (Title, Worlds, Boss, Win).

---

## Phase 3: 1:1 Native C Engine (Zero `.data`/`.bss`, Strict Alignment)

Implement `<app>_game.h` and `<app>_game.c` as portable C (compiles identically on macOS host `cc` and `arm-none-eabi-gcc`):

- **Hard C invariants**:
  - Compile flags: `-mcpu=cortex-a7 -mthumb -mno-unaligned-access -Os -Wall -Wextra -Werror`.
  - **Zero writable globals**: all game state, buffers, sprite structs, and scratchpad live inside one heap-allocated `app_t` struct. Only `static const` tables are allowed.
  - Respect both 32-bit ARGB8888 (`fb32`) and 16-bit RGB565 (`fb16`) framebuffers via `stride`.
- **1:1 Feature Checklist**:
  - Original Splash (`DR_SCR_SPLASH`) -> Title with original medallion/logo/flames & painted font -> Interactive Overworld Map (`map_*.out` exact graph + world panoramas) -> Shop/Inventory -> Gameplay -> Tutorial Popups (`tips.f`) -> Boss Battles (full AI + projectiles + HP bar) -> World Completion Cutscenes -> Secret Bonus Stages.
  - Smooth sub-pixel movement (`4..6 px/tick`) + smooth camera follow + full hero sub-animations (4-dir walk, push, attack/tool + impact spark, hurt).
  - Non-blocking **SMF-0 4-voice polyphonic chord-cycling MIDI player + SFX sequencer** ticked by `MSG_TIMER`, with `SOUND ON/OFF` toggle.

---

## Phase 4: Mocor RTOS Platform Layer & Cave Linking

Implement `<app>_mocor.c` + `<app>_entry.S` + `linker.ld`:

1. **Verified UMS9117 / Mocor 20A APIs** (re-verify if targeting a different base PAC):
   - Heap: `SCI_ALLOCA = 0x880A1D3C` (ARM), `SCI_FREE = 0x880A1D4C` (ARM).
   - Window: `MMK_CreateWin = 0x88364011`, `MMK_GetWinAddData = 0x883652D9`, `MMK_CloseWin = 0x8836674F`, `MMK_CreateWinTimer = 0x88B4ADB5`, `MMK_StopTimer = 0x88B4ADF3`.
   - Display: `LCD_DEV_MAIN = 0x88F0E68C`, `GUILCD_GetPixelFormat = 0x88090C19`, `GUILCD_GetLayerInfo = 0x88B4BD2D`, `GUILCD_InvalidateRect = 0x882EC081` (pass `GUI_RECT_T` by value), `TurnOnBackLight = 0x885F449D`, `AllowTurnOffBackLight = 0x885F44EF`.
   - SFS (`E:\<AppName>\`): `CreateFile = 0x885D4403` (read `0x31`, write `0x22`), `ReadFile = 0x885D4E4F`, `WriteFile = 0x885D4EA7`, `CloseFile = 0x885D4E1D` (never `0x885D45B5`).
   - Audio: `MMISRVAUD_PlayTone = 0x882E2659` (`tone_type=8`, `tone_id=0`, `dur_ms`, `freq_hz`), `MMISRVAUD_StopTone = 0x882E273D` (`tone_type=8`).
   - Language probe: `GetLabelTextByLang = 0x88B50CE9` (`0x40000019` -> check `0x0590..0x05FF` for Hebrew vs English menu label).
2. **Mandatory Safety Rules**:
   - `KEY_RED` (`0xFA18`) MUST return `0` to the OS.
   - `MSG_CLOSE_WINDOW` (`0xF022`) MUST call `StopTone(8)`, `MMK_StopTimer`, `AllowTurnOffBackLight(1)`, and free 100% of allocated heap memory.
   - Never write to `D:\`, never add boot hooks, never touch `KernelImg` or Vaada (`0x88FCB000..0x88FCD000`).
3. **Zero-Cave Allocation & Hook Chaining**:
   - Scan `EXEC_USER_IMAGE.bin` of the target base `.pac` for verified all-zero caves (`>= 4 KB`).
   - Split `.text0` / `.text1` (and `.text2` if needed) in `linker.ld` with `ASSERT(SIZEOF(.data) == 0)` and `ASSERT(SIZEOF(.bss) == 0)`.
   - Chain `<App>MenuHook` and `<App>LabelHook` onto the existing hook pointers in the base PAC so all prior mods remain 100% intact.

---

## Phase 5: Host Visual Verification Gate

1. Build `test_<app>_host.c` with `cc -O2 -Wall -Wextra` against the exact same engine `.c` files.
2. Render PNGs of **every screen**: Splash, Title, World Map, Shop, Tutorial Popup, Regular Gameplay, Boss Battle, Secret Stage, and Cutscene.
3. **Visually inspect every PNG** before building for ARM. Fix any swapped sprite indices, magenta/alpha key artifacts, font spacing, HUD overlaps, or map coordinate issues immediately.

---

## Phase 6: ARM Thumb-2 Build, PAC Patching & Unicorn Verification Gate

1. **Build & Patch (`build_<app>.py`)**:
   - Compile with `arm-none-eabi-gcc -mcpu=cortex-a7 -mthumb -mno-unaligned-access -Os -Wall -Wextra -Werror`.
   - Assert every cave region in `EXEC_USER_IMAGE.bin` is 100% zero before injecting.
   - Patch Main Menu slot + `item_count` and hook pointers; write to a **new** output `.pac` (never modify the base PAC).
   - Verify with `pac_tool.py info`: `delta=+0`, `CRC1 OK`, `CRC2 OK`, and print SHA256.
2. **Unicorn ARM Thumb-2 Emulation (`test_<app>_unicorn.py`)**:
   - Load the patched `EXEC_USER_IMAGE.bin` at `0x88000000`, stub all Mocor APIs (using `user_data=fn` in `uc.hook_add`), and exercise the full lifecycle:
     - `MenuHook` launches app window & passes through other menu IDs.
     - `LabelHook` returns Hebrew/English title & passes through other text IDs.
     - `MSG_OPEN -> Splash -> MIDI tick -> Title -> World Map -> Secret Stage -> Boss Stage -> Tip -> Play -> Move/Glide -> Tool/SFX -> Shop -> KEY_RED (returns 0) -> MSG_CLOSE`.
   - Assert **`len(live_allocs) == 0`**, `bl_allow == [0, 1]`, `timers_stopped`, `tones_played > 0`, and `invalidates > 0`.

---

## Phase 7: Device Packaging & Safe Flash Handoff

1. Package into a clean transfer folder containing:
   - The new output `.pac` (with CRC1/CRC2/SHA256 verified).
   - The exact SD card folder `<AppName>/` ready to copy to `E:\<AppName>\`.
2. Always remind the user:
   - Copy `<AppName>/` to `E:\<AppName>\` on the SD card.
   - Back up NV before flashing and flash **without erasing NV**.
   - Keep known-good recovery `.pac` files on hand; Unicorn verifies ARM code behavior but never replaces a physical device test.
