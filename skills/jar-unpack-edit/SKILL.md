---
name: jar-unpack-edit
description: >-
  Complete methodology and toolkit for unpacking, inspecting, decompiling,
  editing (resources, manifest, bytecode patching, or source recompilation),
  repackaging, and verifying Java and J2ME (.jar/.jad) archives. Use whenever
  the user wants to unpack, reverse-engineer, translate, patch, fix bugs,
  change icons/resolutions/keys, or repackage any .jar file.
---

# JAR Unpack, Reverse-Engineer & Edit Skill

A structured, low-risk methodology for inspecting, unpacking, editing, and repackaging `.jar` archives — covering both **J2ME / MIDP feature-phone apps & games** (Nokia S40, Mocor/Unisoc, KVM, FreeJ2ME) and **standard JVM `.jar` files**.

---

## 0. Golden Rule: Choose the Lowest-Risk Edit Tier

Never decompile and recompile an entire `.jar` when a cleaner, surgical approach works. Pick the **lowest tier** that solves the task:

| Tier | Method | When to Use | Risk |
| :--- | :--- | :--- | :--- |
| **Tier 1** | **Manifest & Resource Edit** | Changing app name, icon, sprites/PNGs, audio, resolution/scaling flags in `MANIFEST.MF`, or external text/localization files. | **Very Low** — `.class` files untouched. |
| **Tier 2** | **Surgical Bytecode / Constant-Pool Patch** | Editing hardcoded strings inside `.class` files, fixing key codes (`-6`/`-7`), screen dimensions (`240x320`), disabling crashes/checks/ads in obfuscated JARs (`a.class`, `b.class`). | **Low** — preserves original obfuscation, stack frames, and class structure. |
| **Tier 3** | **Decompile → Edit Java → Recompile → Preverify** | Adding new features, rewriting complex game/app logic, or fixing multi-method bugs where bytecode patching is impractical. | **Medium–High** — requires matching Java/CLDC target version + J2ME preverification. |

---

## 1. Phase 1 — Safe Unpacking & Structural Audit

Always keep the original `.jar` untouched as `<name>.orig.jar` and work in a clean temporary/project directory.

### 1.1 Inspect Archive Contents & Manifest
```bash
# List all entries with sizes
jar tf app.jar
# Or with Python (also checks ZIP integrity)
python3 -c '
import zipfile
with zipfile.ZipFile("app.jar") as z:
    assert z.testzip() is None, "Corrupt ZIP!"
    for info in z.infolist():
        print(f"{info.file_size:8d}  {info.filename}")
'
```

### 1.2 Extract Cleanly
```bash
mkdir -p work/unpacked
unzip -q app.jar -d work/unpacked
cat work/unpacked/META-INF/MANIFEST.MF
```

### 1.3 Audit Classfile Version, Signatures & Runtime Type
Check the bytecode version of any `.class` file (`javap -v`):
- **Major `45` (Java 1.1) / `46` (1.2) / `47` (1.3):** **J2ME (CLDC 1.0 / 1.1 + MIDP 1.0 / 2.0)**. Requires CLDC preverification if recompiled.
- **Major `52` (Java 8) / `55` (11) / `61` (17) / `65` (21):** **Standard JVM JAR**.

```bash
# Check major version and entry class
javap -v work/unpacked/$(ls work/unpacked/*.class | head -n1 | xargs basename) | grep -E "major version|Classfile"

# Check if JAR is signed (META-INF/*.SF, *.RSA, *.DSA)
ls -la work/unpacked/META-INF/
```

**Important:** If `META-INF/*.SF`, `*.RSA`, or `*.DSA` exist, ANY edit invalidates the signature. You **must** remove those signature files and strip per-entry `SHA1-Digest:` / `SHA-256-Digest:` blocks from `MANIFEST.MF` before repackaging (see Section 5.1).

---

## 2. Phase 2 — Decompilation & Code Analysis

### 2.1 Recommended Decompilers
1. **`jadx`** (best overall for reading obfuscated J2ME & Java JARs; handles switch/try-catch cleanly):
   ```bash
   jadx --deobf -d work/src app.jar
   ```
2. **`cfr`** (best for faithful Java syntax when planning Tier 3 recompilation):
   ```bash
   java -jar cfr.jar app.jar --outputdir work/src_cfr
   ```
3. **`javap -c -p -v`** (ground truth — exact bytecode & constant pool indices for Tier 2 patching):
   ```bash
   javap -c -p -v -cp app.jar ClassName > work/ClassName.javap.txt
   ```

### 2.2 Navigating Obfuscated J2ME JARs (`a.class`, `b.class`, …)
1. **Start from `META-INF/MANIFEST.MF`:** Read `MIDlet-1: <Name>, <Icon>, <MainClass>`. That `<MainClass>` extends `javax.microedition.midlet.MIDlet` (`startApp`, `pauseApp`, `destroyApp`).
2. **Locate the main Canvas:** Search decompiled source for `extends Canvas` or `extends GameCanvas` or `setCurrent(`.
3. **Locate input handling:** Search for `keyPressed(`, `keyReleased(`, `getGameAction(`.
   - Common J2ME softkey codes: Left Softkey = `-6` (Nokia/standard) or `-21` (Motorola); Right Softkey = `-7` or `-22`; Fire/OK = `-5`; Up/Down/Left/Right = `-1/-2/-3/-4`.
4. **Locate rendering & screen sizing:** Search for `getWidth()`, `getHeight()`, `paint(Graphics`, `drawImage(`, `drawString(`, `setClip(`.
5. **Locate packed assets:** Search for `getResourceAsStream(` — shows exact filenames and binary unpacking logic (`.dat`, `.pak`, `.bin`, `.lng`, `.res`).
6. **Locate persistence:** Search for `RecordStore.openRecordStore(`.

---

## 3. Phase 3 — Editing Strategies

### Tier 1: Manifest & Resource Editing (No Bytecode Changes)

#### A. Editing `META-INF/MANIFEST.MF`
JAR manifests have **strict formatting rules** (violating them causes J2ME loaders to silently reject or crash):
- Encoding: **UTF-8** (no BOM).
- Line endings: **CRLF (`\r\n`)**.
- Line length: **Max 72 bytes per line**; longer lines wrap with `\r\n ` (CRLF + single space).
- Must end with a **blank trailing newline** (`\r\n\r\n` or `\r\n`).
- Useful J2ME display/scaling attributes (supported by Nokia S40 / Mocor / FreeJ2ME):
  ```text
  MIDlet-Name: My Game
  MIDlet-Icon: /icon.png
  Nokia-MIDlet-Original-Display-Size: 176,208
  Nokia-MIDlet-Target-Display-Size: 240,320
  MIDlet-ScreenMode: FULLSCREEN
  MIDlet-Touch-Support: False
  ```

#### B. Editing PNG Images / Icons / Sprites
J2ME PNG decoders are strict! When replacing or editing PNGs:
- Keep **exact pixel dimensions** unless you also patch the sprite/atlas coordinates in code or `.dat` headers.
- Save as **non-interlaced** PNG (`interlace=0`), 8-bit RGB/RGBA or indexed palette (no 16-bit channels, no exotic chunks).
- Optimize with `pngcrush` / `oxipng` / Pillow (`img.save(path, format="PNG", optimize=True)`).
- For `MIDlet-Icon`, standard feature-phone sizes are `16x16`, `24x24`, `32x32`, or `48x48`.

#### C. Editing Text / String Tables & Hebrew RTL Localization
1. **External `.txt` / `.lng` / `.dat` string files:**
   - Check how the class reads them:
     - `DataInputStream.readUTF()`: 2-byte **big-endian** byte-length prefix followed by Modified UTF-8 bytes. **Never** change string length without updating the 2-byte prefix!
     - Null-terminated or newline-delimited UTF-8 / Windows-1255.
2. **Hebrew RTL on J2ME:**
   - Most J2ME games do **not** run a BiDi algorithm and draw strings Left-to-Right.
   - If the game uses a custom bitmap font or `Graphics.drawString()` without OS BiDi, visually reverse Hebrew runs (keeping digits/LTR substrings in logical order) and verify on the emulator.
   - Verify the target font actually contains Hebrew glyphs (`U+05D0..U+05EA`) — custom bitmap-font games need Hebrew glyphs added to their font sprite sheet + character-map table.

---

### Tier 2: Surgical Bytecode & Constant-Pool Patching

Best for obfuscated JARs (`a.class`, `b.class`) where decompiled Java won't cleanly recompile.

#### A. Constant-Pool `CONSTANT_Utf8` String Patching (Python)
A `.class` file starts with `0xCAFEBABE`, minor/major version, then `constant_pool_count` entries. To change a string literal (e.g., menu title, URL, resource filename) without touching any bytecode offsets:
1. Parse the Constant Pool (`tag 1` = `CONSTANT_Utf8`: `u1 tag, u2 length, u1 bytes[length]`).
   - Remember: `CONSTANT_Long` (`tag 5`) and `CONSTANT_Double` (`tag 6`) consume **2** pool slots!
2. Replace the exact `CONSTANT_Utf8` entry's `length` + UTF-8 bytes (Modified UTF-8).
3. Write the rest of the `.class` file verbatim — **all bytecode offsets, attributes, and StackMapTables remain 100% valid!**

#### B. Instruction-Level Bytecode Patching
Use **Krakatau** (disassemble `.class` → `.j` assembly → edit → reassemble `.class`) or **Recaf** (GUI/CLI bytecode editor) or direct Python patching:
```bash
# Disassemble single class to editable bytecode assembly
python3 -m Krakatau.disassemble -out work/asm work/unpacked/a.class

# Edit work/asm/a.j (e.g., change bipush -6, sipush 240, or nop out a check)

# Reassemble back to .class
python3 -m Krakatau.assemble -out work/unpacked work/asm/a.j
```

**Common surgical J2ME bytecode patches:**
- **Fix Softkey / Key Code mismatch:** Locate `bipush -6` / `bipush -7` (or `tableswitch`/`lookupswitch` in `keyPressed(I)V`) and remap to the device's actual key codes.
- **Fix hardcoded screen size:** Replace `sipush 176` / `sipush 208` (or `128`/`160`) with `sipush 240` / `sipush 320`, or call `aload_0; invokevirtual Canvas.getWidth()I`.
- **Bypass a crash / null check / network call:** Replace `invokestatic`/`invokevirtual` with `pop` (for each arg) + `nop` (or push dummy return value `iconst_0`/`aconst_null`), keeping exact **stack depth balance**!
- **J2ME StackMap caveat:** If you change branch targets or add local variables in a CLDC 1.1 class (`major >= 47`) that has a `StackMap` attribute, you **must** run `preverify` afterward (or keep byte lengths identical using `nop` padding so branch offsets don't shift!).

---

### Tier 3: Decompile → Edit Java → Recompile → Preverify

Use when you need substantial logic changes.

#### A. Recompile Only the Modified Class(es)
Never recompile unchanged obfuscated classes! Put the **original `app.jar`** on `-classpath` so `javac` resolves all untouched obfuscated classes directly:
```bash
# For Standard JVM JAR (e.g. Java 8 target):
javac --release 8 -cp app.jar -d work/classes work/edited/com/example/MyClass.java

# For J2ME (CLDC 1.1 + MIDP 2.0):
javac -source 1.3 -target 1.1 \
  -bootclasspath /path/to/cldcapi11.jar:/path/to/midpapi20.jar \
  -cp app.jar \
  -d work/classes \
  work/edited/MyCanvas.java
```
*(If `javac` on modern JDK drops `-source 1.3`, use JDK 8 or compile with `--release 8` and downgrade/preverify with ProGuard `-target 1.1 -microedition`.)*

#### B. Mandatory J2ME Preverification
Real J2ME devices (Nokia S40, Mocor RTOS / Unisoc, JBlend, KVM) **reject** un-preverified classes with `VerifyError` or silent crash:
```bash
# Option 1: WTK / Sun Java ME preverify
preverify -classpath /path/to/cldcapi11.jar:/path/to/midpapi20.jar:app.jar \
  -d work/preverified work/classes

# Option 2: ProGuard microedition preverification (works on macOS/Linux with any JDK)
java -jar proguard.jar \
  -injars work/classes \
  -outjars work/preverified.jar \
  -libraryjars /path/to/cldcapi11.jar \
  -libraryjars /path/to/midpapi20.jar \
  -libraryjars app.jar \
  -dontshrink -dontoptimize -dontobfuscate \
  -microedition
```

#### C. Merge Modified `.class` Back into `work/unpacked/`
Copy **only** the recompiled & preverified `.class` file(s) (including any inner classes `MyCanvas$1.class`!) into `work/unpacked/`, overwriting the originals.

---

## 4. Phase 4 — Clean Repackaging & `.jad` Generation

### 4.1 Strip Stale Signatures & OS Junk
Before zipping:
```bash
# Remove invalidated signatures if present
rm -f work/unpacked/META-INF/*.SF work/unpacked/META-INF/*.RSA work/unpacked/META-INF/*.DSA
# Remove macOS junk
find work/unpacked -name ".DS_Store" -delete
rm -rf work/unpacked/__MACOSX
```
If `MANIFEST.MF` had per-file `Name:` / `SHA1-Digest:` sections, keep only the main header block (everything before the first blank line + `Name:`).

### 4.2 Repackage `.jar` Properly
Always place `META-INF/MANIFEST.MF` **first** in the archive and use standard DEFLATE compression (no ZIP64, no extra macOS Unix UID/GID fields if targeting old phones):
```python
import os, zipfile

def pack_jar(src_dir, out_jar):
    manifest_rel = "META-INF/MANIFEST.MF"
    with zipfile.ZipFile(out_jar, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        # 1. Write MANIFEST.MF first
        mpath = os.path.join(src_dir, manifest_rel)
        if os.path.exists(mpath):
            z.write(mpath, manifest_rel)
        # 2. Write all other files in deterministic order
        for root, dirs, files in os.walk(src_dir):
            dirs.sort()
            for fn in sorted(files):
                if fn == ".DS_Store":
                    continue
                full = os.path.join(root, fn)
                rel = os.path.relpath(full, src_dir).replace(os.sep, "/")
                if rel == manifest_rel:
                    continue
                z.write(full, rel)
```

### 4.3 Generate Matching `.jad` (for J2ME)
Many feature phones and emulators read `.jad` metadata alongside `.jar`:
```python
import os

def make_jad(jar_path, manifest_path, jad_path):
    size = os.path.getsize(jar_path)
    jar_name = os.path.basename(jar_path)
    raw = open(manifest_path, "rb").read().decode("utf-8")
    lines = [l.rstrip("\r\n") for l in raw.splitlines() if l.strip()]
    # Keep MIDlet-* / MicroEdition-* / Nokia-* properties, skip Manifest-Version
    out = [l for l in lines if not l.startswith("Manifest-Version:") and not l.startswith("Created-By:")]
    out.append(f"MIDlet-Jar-Size: {size}")
    out.append(f"MIDlet-Jar-URL: {jar_name}")
    open(jad_path, "wb").write(("\r\n".join(out) + "\r\n").encode("utf-8"))
```

---

## 5. Phase 5 — Verification Checklist

Run **all** checks before declaring the edited JAR ready:

1. **ZIP & Manifest Integrity:**
   - `zipfile.testzip() is None`
   - `META-INF/MANIFEST.MF` is present, UTF-8, CRLF, no lines > 72 bytes, ends with newline.
   - Zero `.DS_Store`, `__MACOSX`, or stale `.SF`/`.RSA` files.
2. **Classfile Sanity:**
   - Every modified `.class` starts with `0xCAFEBABE`, has the expected `major_version` (matches original JAR), and passes `javap -v` with zero errors.
   - For J2ME: confirm `StackMap` attribute is present (preverified) on any recompiled `.class`.
3. **Diff Check:**
   - Compare file list against `<name>.orig.jar` so no assets or inner classes (`Foo$1.class`) were accidentally dropped.
4. **Runtime Verification:**
   - **J2ME JAR:** Launch in `FreeJ2ME` / `KEmulator` (at target resolution, e.g., `240x320`), test startup, menus, key input (D-pad, OK, Left/Right softkeys), gameplay, sound, and save/load (`RecordStore`).
   - **Standard JVM JAR:** Run `java -jar edited.jar` and exercise modified code paths.
   - **Never claim emulator pass = physical device pass** — note any hardware-specific checks still needed on the real phone (heap/RAM limits, softkey codes, font rendering).

---

## 6. Quick Troubleshooting Reference

| Symptom | Likely Cause | Fix |
| :--- | :--- | :--- |
| `Invalid JAR` / refuses to install on phone | Bad `MANIFEST.MF` line wrap (>72B), missing trailing `\r\n`, BOM, or stale `.SF`/`.RSA` signature. | Rewrite `MANIFEST.MF` in clean UTF-8 CRLF, strip `.SF`/`.RSA`, update `MIDlet-Jar-Size` in `.jad`. |
| `VerifyError` / `ClassFormatError` on J2ME | Recompiled `.class` uses Java 8+ major version or was not preverified for CLDC 1.1. | Compile to target `1.1`/`1.3` and run `preverify` or ProGuard `-microedition`. |
| Game freezes / white screen after resource edit | Edited PNG is interlaced/16-bit, or string length in `.dat` doesn't match its `u16` length prefix. | Re-save PNG as non-interlaced 8-bit; update `u16` big-endian length prefix for `readUTF()` strings. |
| Softkeys (`אישור`/`חזרה`) don't respond | Game expects Motorola (`-21`/`-22`) or Siemens keys instead of Nokia/Mocor (`-6`/`-7`). | Tier 2 bytecode patch in `keyPressed(I)V` to remap softkey constants. |
| Screen cropped or tiny corner | Hardcoded `128x160` or `176x208` canvas dimensions. | Add `Nokia-MIDlet-Original-Display-Size` + `Target-Display-Size` to `MANIFEST.MF` or patch canvas constants. |
