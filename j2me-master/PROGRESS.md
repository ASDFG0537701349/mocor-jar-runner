# Progress (2026-12-29)

## State
Version 0.1.0 works on Linux aarch64 (Ubuntu 24.04). Skill linked into `~/.claude/skills` and `~/.agents/skills`;
`gemini skills list` shows it. Not committed to git.

## Done and checked
`bin/j2me-master-selftest` (8 tests): build, preverification, packaging/JAD, inspect, four decompilers,
navigation, screenshots, baseline stability, string patch, class recompile, resource swap, visual diff,
crash and hang detection, report, CLI. Manual: third-party JAR (JTube 2.90.1): analysis, decompile, single-class
recompile with identical screens; RMS persistence; new/unpack/package/preverify/versions/restore.

## Open
1. **macOS Apple Silicon not run.** On the Mac: `bash scripts/setup.sh && bin/j2me-master-selftest`.
   Likely friction: Gatekeeper/`com.apple.quarantine` on the Sporeflower binary; baselines made on Linux
   will differ slightly because fonts differ.
2. Preverification output not validated by a real CLDC VM or device.
3. Codex not installed, so skill discovery there is unverified.
4. JTube startup NullPointerException in FreeJ2ME-Plus: cause unknown.
5. No automated detection of clipped or overlapping text; no audio check; no touch (pointer) input.
6. Missing Nokia UI classes (e.g. TextEditor): a class using them cannot be recompiled here.
7. No bytecode assembler integrated (Krakatau/Recaf untested); multi-MIDlet selection needs key steps.
8. `jar_runner` host build fails on Linux; it could become a second emulator backend.

## Next
Run on the Mac, then item 8.
