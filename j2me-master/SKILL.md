---
name: j2me-master
description: Analyse, decompile, edit, rebuild, preverify and test Java ME (J2ME / MIDP / CLDC) JAR and JAD applications, driving a headless emulator with scripted keys, real screenshots and visual regression. Use whenever the task involves a J2ME game or app (.jar/.jad), a MIDlet, or checking how such an app looks or behaves.
---

# j2me-master

`J=<this skill's directory>/bin/j2me-master`. First use on a machine: `bash <dir>/scripts/setup.sh`, then `$J doctor`.
Every command has `--help`; `inspect`, `decompile`, `build`, `test`, `compare`, `doctor` accept `--json`.
Exit codes: 0 ok, 1 the check or build failed, 2 usage or environment error.

## Workflow for a JAR the user gives you

1. `$J import app.jar work/app` copies the original (read-only, hashed), unpacks it and writes `reports/JAR_ANALYSIS.md`. Never edit `original/` or `unpacked/`.
2. Before changing anything, write `work/app/tests/*.yaml` (see `docs/scenarios.md`) and record the original:
   `$J test work/app --jar work/app/original/app.jar --update-baseline`. **Open the screenshots and look at them.**
3. Make the smallest change that does the job, in this order of preference:
   | Change | How |
   |---|---|
   | image, sound, data file | `$J resources replace work/app <member> <file>`, or put it under `res/` |
   | manifest attribute | `manifest:` map in `project.yaml` (`null` removes) |
   | a string in code | `$J resources strings work/app`, then `$J resources set-string work/app "old" "new" [--class a.class]` |
   | logic | `$J decompile work/app`, copy **only the class you edit** from `decompiled/best/` to `src/`, edit |
4. `$J build work/app`, then `$J test work/app`, then `$J report work/app`.
5. Read the diff images in `screenshots/diff/`. A WARNING is expected where you made a change; anywhere else it is a regression.

New app: `$J new myapp`, edit `src/`, then build and test.

## Rules

- A status is PASS only if the command reported it. Say what was NOT RUN. Emulator success is **not** device compatibility.
- Look at screenshots yourself. Automatic checks cannot see clipped text, overlaps, wrong colours or a bad layout.
- `decompile` marking a class "compiles" does not mean it behaves the same. In obfuscated JARs, recompiling a class can fail to link against the originals (the build says so); use `set-string`, a resource change, or a bytecode patch in `patched/` instead.
- Keys: `UP DOWN LEFT RIGHT OK SOFT_LEFT SOFT_RIGHT BACK 0-9 STAR HASH RAW:<code>`. `BACK` sends the right soft key; this emulator puts a lone Command on the **left** one.
- The emulator draws Hebrew with BiDi. Many phones do not: never reverse strings, or declare RTL correct, on emulator evidence alone.
- Emulated code runs unsandboxed in a local JVM. Do not run a JAR you have reason to distrust. HTTP/socket traffic is blocked by default (`block_network`).

## When something fails

Read `logs/javac.log`, `logs/proguard.log`, `logs/<scenario>.log` (grep for WARNING/ERROR, skip DEBUG), fix the cause, rerun the whole scenario set.
Blank screen: increase `settings: {boot_wait_ms: ...}`. Wrong size: `resolution: 176x208`. App needs data from a server: `settings: {block_network: false}` after asking the user.
Restore an earlier build: `$J versions work/app`, `$J restore work/app <file>`.

## Saving context

Read `JAR_ANALYSIS.md` summary sections, not `jar_analysis.json` whole. Grep `decompiled/best/` instead of reading every class. View a screenshot only when its comparison is not PASS or it is new.
