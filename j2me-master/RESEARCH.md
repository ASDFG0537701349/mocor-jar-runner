# Research and decisions (2026-12-29)

"Tested" means run here, on Ubuntu 24.04 aarch64. Nothing was run on macOS.
GitHub facts (licence, activity, latest release) were read from the GitHub API on this date.

## Decompilers

| Tool | Version | Licence | Result on JTube 2.90.1 (72 top-level classes, obfuscated): compile against original JAR |
|---|---|---|---|
| [Sporeflower](https://github.com/hourianto/sporeflower) | v2026.12.11.55.1 | see repo | 63 compile. Native binary (linux/macos arm64), no Java. Writes a fake `defaultpkg` package, which we strip. Its repo says it is developed by AI agents; the older Vineflower fork is on a `legacy` branch. |
| [Vineflower](https://github.com/Vineflower/vineflower) | 1.12.0 | Apache-2.0 | 52. Needs Java 17. |
| [Procyon](https://github.com/mstrobel/procyon) | 0.6.0 (2022) | Apache-2.0 per project | 47. Can emit generics that `-source 1.3` rejects. |
| [CFR](https://github.com/leibnitz27/cfr) | 0.152 (2021) | MIT | 43, and 7 with "unable to structure" markers. |

All four recovered the two classes of the demo app. **Decision:** run all four and pick per class.
One app is a small sample; it is not a general ranking. jadx (1.5.7, Apache-2.0) was not tested.

A first version of the compile check reported nearly everything as compiling, because javac stops
reporting some files once others fail. It now removes failing files and repeats, and requires the expected
`.class` to appear.

## Bytecode

- `javap` (JDK 8) is available for ground truth.
- Own reader (`scripts/classfile.py`) for analysis and string patching: no JVM, and appending a constant-pool
  entry keeps offsets and stack maps valid.
- [ASM](https://asm.ow2.io/) ships inside FreeJ2ME-Plus; not used directly.
- [Recaf](https://github.com/Col-E/Recaf) (MIT, 4.0.0-alpha, mac-aarch64 build exists) and
  [Krakatau](https://github.com/Storyyeller/Krakatau) (Apache-2.0, no release binaries): not tested.
  Instruction-level patching is therefore manual: put the patched class in `patched/`.

## Build and preverification

- JDK 8 (Temurin on Linux, Zulu on macOS, because Temurin has no macOS arm64 JDK 8): emits class version 45-47.
- API stubs `org.microemu:cldcapi11` and `midpapi20` 2.0.4 from Maven Central, plus `vendor-stubs.jar` generated from
  the emulator for Nokia and optional-JSR classes (signatures may differ from real SDKs; some, such as
  `com.nokia.mid.ui.TextEditor`, are absent).
- [ProGuard](https://github.com/Guardsquare/proguard) 7.10.0 (GPL-2.0) `-microedition` preverifies. We check that
  branching methods carry `StackMap`. **No real CLDC verifier was available to validate the maps.**
- Sun/WTK `preverify`, Java ME SDK and Wireless Toolkit: not tested (no arm64 distribution identified here).
- Ant, Gradle, Maven: not used; the build is a few javac/ProGuard calls.

## Emulators

| Emulator | Finding |
|---|---|
| [FreeJ2ME-Plus](https://github.com/TASEmulators/freej2me-plus) (GPL-3.0, commit `c9bfe279`, updated this week) | **Chosen.** Compiles with plain javac; `MobilePlatform` offers load, key events and a framebuffer, so `harness/J2MRunner.java` drives it headless without Xvfb. |
| [FreeJ2ME](https://github.com/hex007/freej2me) | Upstream of Plus; not run. |
| [MicroEmulator](https://github.com/barteo/microemu) | Repository archived; not run. |
| [J2ME Loader](https://github.com/nikita36078/J2ME-Loader) (Apache-2.0) | Android app; not run. |
| [KEmulator](https://github.com/shinovon/KEmulator) | Not run. |
| this repository's `jar_runner` host build | Does not build on Linux (gcc `-Werror=array-bounds`); left unchanged. |

Findings from driving FreeJ2ME-Plus:
- Until the per-app settings are applied, the screen is tinted by the default green mask.
- A pending `setCurrent` clears the input queue, so the liveness probe uses `callSerially`.
- A single `Command` is placed on the left soft key.
- Hebrew is drawn with BiDi by Java 2D, which real devices may not do.
- JTube shows a `NullPointerException` screen at startup, with or without network, for the original JAR as well.
  Cause not determined; treat as an emulator/app compatibility gap.

## Automation and images

Internal API instead of PyAutoGUI/window capture (exact framebuffer, no display). SSIM is a small numpy
implementation (uniform 8x8 window), so OpenCV and scikit-image are not dependencies. OCR: tesseract, optional.

## Agent skill locations

- Claude Code: `~/.claude/skills/<name>/SKILL.md`, symlinks followed ([docs](https://code.claude.com/docs/en/skills)).
- Codex: `~/.agents/skills` ([docs](https://learn.chatgpt.com/docs/build-skills)); Codex is not installed here.
- Gemini CLI: `~/.gemini/skills` or the `~/.agents/skills` alias ([docs](https://geminicli.com/docs/cli/skills/)).
