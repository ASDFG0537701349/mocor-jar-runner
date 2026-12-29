# jar_runner — JVM upgrade plan (Diamond Rush / heavy MIDP 2.0)

Target: Gameloft *Diamond Rush* 240x320 (`~/Downloads/diamondrus_lybcoaz8.jar`, 304 KB, CLDC-1.0, MIDP-2.0).
Facts from `javap` of the real jar:
- `i extends GameCanvas implements Runnable` (194 KB class!, main loop in `run()` thread),
  `h implements Runnable, PlayerListener` (sound thread, `wait/notify`), `GloftDIRU extends MIDlet`.
- Resources: custom Gameloft packs (`*.f`, `w*.bin`) via `getResourceAsStream` + `InputStream.read/skip`.
- Images: `Image.createImage(II)` offscreen, `createImage([BII)` (PNG built in memory), `createRGBImage`,
  `drawImage`, `drawRegion`, `setClip/clipRect`, `translate`.
- 64-bit: `currentTimeMillis`, `lcmp/ladd/lsub/lshl/lor/land/lxor/lushr`, `long[]` (`laload/lastore`).
- Control flow: 100 `tableswitch`, 65 `lookupswitch`, 39 methods with exception tables, `athrow`,
  `multianewarray`, `dup_x1/dup_x2/dup2`.
- No float/double opcodes; no NokiaUI. RMS: `openRecordStore/getRecord/setRecord/addRecord/getNumRecords`.

## Architecture

```
jar_runner/
  jr_pal.h        platform layer: alloc, ticks, file I/O (UTF-16 paths), log
  pal_mocor.c     PAL on Mocor (SCI_ALLOCA, SFS_*, SCI_GetTickCount)
  jar_zip.c       streaming ZIP: only central directory in RAM, entries inflated on demand from SFS
  jvm.h           VM types (classes, objects via 32-bit handles, threads)
  jvm_class.c     class loader, inheritance, field layout, <clinit>, library (synthetic) classes
  jvm_heap.c      handle table, compact typed arrays, strings, mark-sweep GC
  jvm_interp.c    interpreter (full CLDC 1.0 int+long opcode set), exceptions, green threads, scheduler
  jvm_natives.c   java.lang / java.io / java.util natives (hash-dispatched, table generated)
  jvm_lcdui.c     MIDP 2.0 lcdui + game + rms + media natives
  jvm_gfx.c       RGB565+alpha surfaces, clip, blits, drawRegion transforms, drawRGB, primitives, font
  jvm_png.c       PNG decoder (types 0/2/3/4/6, depths 1..16, tRNS, Adam7)
  natives.def     native method list -> gen_natives.py -> jvm_natives_gen.c (FNV-1a hash table)
  jar_ui.c        Mocor launcher window + game host (timer-driven scheduler, LCD blit)
  host/           macOS harness: runs a real .jar headless, scripted keys, dumps frames to PNG
```

Key design points:
- **References are 32-bit handles** (index into object table) — identical behaviour on 64-bit host & ARM.
- **Typed compact arrays**: `byte[]/boolean[]` 1 B/elem, `short[]/char[]` 2 B, `int[]/Object[]` 4 B, `long[]` 8 B.
- **Green threads**: each `Thread` owns a slot stack + frame stack; interpreter is non-recursive, so any
  thread can be suspended at `sleep/yield/wait` or at slice end. One Mocor timer tick runs the scheduler
  for a bounded time budget, never blocking the OS.
- **Exceptions**: VM-raised (NPE, AIOOBE, ArithmeticException, ClassCast, NegativeArraySize) and `athrow`,
  unwound via the `Code` exception table with subclass matching.
- **GC**: mark-sweep; precise for heap (per-class ref bitmaps, typed arrays) and statics, conservative for
  thread stacks. Runs only at scheduler safe points (or on allocation failure).
- **Graphics**: images are RGB565 + optional 8-bit alpha plane (3 B/px only when needed, else 2 B/px).
  The screen is a 240x320 RGB565 surface; the UI blits it to the LCD (565 or ARGB8888).
- **RMS**: one file per store next to the jar: `<jar path minus .jar>.<store>.rms`
  (avoids needing a mkdir API on SFS).
- **Native dispatch** by 32-bit FNV-1a hash of `class.name+desc` (≈8 B/entry in ROM instead of strings).

## Stages
1. PAL + streaming ZIP/inflate + resource streams (`getResourceAsStream`, `InputStream`, `DataInputStream`,
   `ByteArrayInputStream`).
2. VM core: class loader with inheritance/`<clinit>`, all int/long/array/switch/exception opcodes,
   `System.arraycopy`, strings/StringBuffer/Hashtable/Vector, threads + scheduler, GC.
3. MIDP: PNG, Image (immutable/mutable/RGB), Graphics (clip, translate, drawImage anchors, drawRegion
   8 transforms, drawRGB alpha, rects/lines/triangles/arcs, built-in font), Canvas/GameCanvas/Display,
   key mapping + `getKeyStates`, RecordStore on SFS, media stubs.
4. Host harness on macOS: run Diamond Rush, script keys, dump PNG frames, fix until gameplay renders.
5. ARM build: `-mcpu=cortex-a7 -mthumb -Os -Wall -Wextra -Werror`, `data=0 bss=0`, size vs. free caves,
   integration in the `_custom` PAC copy (never the `dr5` base), `fixcrc` + `info` CRC1/CRC2 OK.

## Status 2026-12-24 — stage 4 (device integration) done, not device-tested

- `make arm`: 0 warnings, data=0 / bss=0, ~62 KB .text (objects); linked image 66.6 KB.
- `build_jar.py` → `~/Downloads/TEST_6_holybooks_plus_epub_v26_v28_menus_dr5_custom_jar.pac` (input `_dr5_custom.pac`,
  never overwritten; CRC1/CRC2 OK). Change map: `build/pac/PATCHES.txt`.
- Entry: games hub external slot 0x88F4F940 ("DRL1", games_v22/g_ext.c). **Replaces the native Diamond Rush port** in
  that PAC (its two caves are cleared and reused). Hub card "דיימונד ראש" now opens the JAR list
  (E:\Games\, E:\, D:\); OK/LSK runs, RSK closes, KEY_RED always to the OS.
- Code is scatter-packed per function into 26 caves: zero runs ≥ 0x88D00000 that end on a 1 KB boundary and that no
  word in UserImg points into. Risk: a cave that is really zero-valued firmware data. Every branch stays inside the caves.
- Firmware facts verified in UserImg: CloseFile 0x885D4E1D (0x885D45B5 takes a path = CreateDirectory), WriteFile
  0x885D4EA7, SFS_FIND_DATA length @+0x18 (attr @+0x14, name @+0x1C).
- VM clock is host-driven (`jvm_tick(vm, elapsed_ms, max_steps)`): 30 ms timer, 400K bytecodes per tick.
- Memory: Diamond Rush peaks at 1.39 MB heap, largest block 190 KB (i.class). Low memory → `vm->fatal` → launcher
  shows "הפעלה נכשלה" (tested with -m 300/800/1200, no leaks).
- Old interpreter moved to `legacy/jar_vm.c` (not built).
