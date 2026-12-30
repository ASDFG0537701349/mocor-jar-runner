#!/usr/bin/env python3
"""Build the JAR runner (MIDP VM) into a NEW PAC.

The VM is ~66 KB of Thumb code, and no single free cave in UserImg is that big. So every function
and rodata block is its own input section (-ffunction-sections / -fdata-sections), and this script
packs them first-fit-decreasing into many verified-free zero caves through a generated linker script.

Entry: the games hub external-window slot (games_v22/g_ext.c) at 0x88F4F940: `b.w JarRunner_Open`
followed by the magic "DRL1". This slot held the native Diamond Rush port, so this PAC replaces that
port with the JAR runner (which runs the real Diamond Rush .jar). Its two caves are freed and reused.

usage: build_jar.py [in.pac] [out.pac]      (refuses to overwrite the input or the dr5 originals)
"""
import os, re, struct, subprocess, sys, bisect

HERE = os.path.dirname(os.path.abspath(__file__))
DL = os.path.expanduser("~/Downloads")
IN_PAC = sys.argv[1] if len(sys.argv) > 1 else os.path.join(DL, "TEST_6_holybooks_plus_epub_v26_v28_menus_dr5_custom.pac")
OUT_PAC = sys.argv[2] if len(sys.argv) > 2 else os.path.join(DL, "TEST_6_holybooks_plus_epub_v26_v28_menus_dr5_custom_jar.pac")
PAC_TOOL = os.path.expanduser("~/.gemini/antigravity/scratch/mocor-apps-release/skill/scripts/pac_tool.py")
TC = "/opt/homebrew/bin/arm-none-eabi-"
B = 0x88000000
MENU_HEAD, LABEL_HEAD = 0x88E6811C, 0x88EF40C4
TOOLS_CNT_VA   = 0x881404AC
TOOLS_ITEM1_VA = 0x88D87C18
TOOLS_ITEM6_VA = 0x88D87CE0
JAR_MENU_ID    = 0x000B0F90
JAR_LABEL_ID   = 0x4000F009
# Byte patches carried over from sibling PACs: only BT AirPods fix (0x88560E30 & 0x88563370).
OVERLAYS = [(os.path.join(DL, "TEST_6_holybooks_plus_epub_v26_v28_menus_dr5_custom.pac"),
             os.path.join(DL, "TEST_6_holybooks_plus_epub_v26_v28_menus_dr5_custom_airpods.pac"))]
DR_CAVES = []   # keep native Diamond Rush intact in the Games hub!
# Written later by pac_build/build_all.py at fixed addresses without checking that they are free: menu table and
# menu_order code, main-menu icons and their index. Never place jar_runner code there.
RESERVED = [(0x88F293C0, 0x88F2A800), (0x88F7B300, 0x88F7F000), (0x88EF9E80, 0x88F00400), (0x88D9FD20, 0x88DAE000),
            (0x88F52C00, 0x88F53000)]   # theme/night.c
PROTECTED = {os.path.basename(p) for p in (
    "TEST_6_holybooks_plus_epub_v26_v28_menus_dr5.pac",
    "TEST_6_holybooks_plus_epub_v26_v28_menus_dr5_custom.pac",
    "TEST_6_holybooks_plus_epub_v26_v28_menus_dr5_custom_airpods.pac")}
SRC = ["jar_zip.c", "jvm_class.c", "jvm_heap.c", "jvm_interp.c", "jvm_natives.c", "jvm_lcdui.c", "jvm_screen.c", "jvm_date.c", "jvm_math.c", "jvm_gfx.c",
       "jvm_png.c", "jvm_rms.c", "jvm_m3g.c", "jvm_m3g_render.c", "jvm_m3g_loader.c", "jvm_natives_gen.c", "pal_mocor.c", "jar_ui.c", "entry.S"]
CFLAGS = ["-mcpu=cortex-a7", "-mthumb", "-mno-unaligned-access", "-Os", "-Wall", "-Wextra", "-Werror",
          "-ffreestanding", "-fno-builtin", "-fno-tree-loop-distribute-patterns", "-nostdlib", "-ffunction-sections", "-fdata-sections", "-fno-common", "-fno-merge-constants"] + os.environ.get("APP_CFLAGS", "").split()
LFLAGS = ["-mcpu=cortex-a7", "-mthumb", "-nostdlib", "-Wl,--gc-sections",
          "-Wl,--undefined=JarMenuHook", "-Wl,--undefined=JarLabelHook",
          "-Wl,-e,JarMenuHook", "-Wl,--no-warn-rwx-segments"]
MIN_CAVE = 256
CAVE_MIN_VA = 0x88D00000

def run(cmd, **kw):
    return subprocess.run(cmd, check=True, **kw)

def find_caves(img):
    """Padding zero runs nothing points into (no aligned word anywhere in UserImg holds an address inside),
    trimmed by a 64-byte guard after whatever precedes them, plus the freed DR caves."""
    img = bytearray(img)
    for lo, hi in DR_CAVES:
        img[lo - B:hi - B] = bytes(hi - lo)
    runs = [(m.start() + B, m.end() + B) for m in re.finditer(rb"\x00{512,}", img)]
    starts = [r[0] for r in runs]
    top = {}
    for w in struct.unpack_from("<%dI" % (len(img) // 4), img):
        if B <= w < B + len(img):
            i = bisect.bisect_right(starts, w) - 1
            if i >= 0 and runs[i][0] <= w < runs[i][1]:
                top[i] = max(top.get(i, 0), w)
    caves = list(DR_CAVES)
    for i, (lo, hi) in enumerate(runs):
        if any(lo < dh and hi > dl for dl, dh in DR_CAVES):
            continue
        # only alignment padding in the resource area (where earlier mods already run): the run must end
        # exactly on a 1 KB boundary; zero-valued firmware data rarely does, padding before an aligned blob does
        if lo < CAVE_MIN_VA or hi % 0x400:
            continue
        s = max(lo + 64, top.get(i, 0) + 64)
        s = (s + 63) & ~63
        e = hi & ~7
        if any(s < rh and e > rl for rl, rh in RESERVED):
            continue
        if e - s >= MIN_CAVE:
            caves.append((s, e))
    ref = os.environ.get("JAR_CAVES_FROM")          # stable build: only caves the given earlier PAC already used
    if ref:
        import pac_tool
        r = open(ref, "rb").read(); ue = next(x for x in pac_tool.parse_pac(r)["entries"] if x["id"] == "UserImg")
        old = r[ue["offset"]:ue["offset"] + ue["size"]]
        caves = [(l, h) for l, h in caves if any(old[l - B:h - B])]
    return caves

def parse_map(path):
    """Input sections that made it into .text of the measuring link: (pattern, size, align)."""
    secs, lines = [], open(path).read().split("\n")
    i = 0
    rx = re.compile(r"^ (\.(?:text|rodata)\S*)\s*(?:\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+))?$")
    while i < len(lines):
        m = rx.match(lines[i])
        if m:
            name, addr, size, fn = m.groups()
            if addr is None and i + 1 < len(lines):
                m2 = re.match(r"^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)$", lines[i + 1])
                if m2:
                    addr, size, fn = m2.groups(); i += 1
            # mergeable strings: the linker folds them into the first section, so take the size from before that
            rl = re.match(r"^\s+0x([0-9a-f]+) \(size before relaxing\)$", lines[i + 1]) if i + 1 < len(lines) else None
            if rl:
                size = "%x" % max(int(size, 16), int(rl.group(1), 16)); i += 1
            if addr and int(size, 16) > 0:
                secs.append((name, int(addr, 16), int(size, 16), fn))
        i += 1
    out = []
    for name, addr, size, fn in secs:
        am = re.match(r"(.*/)?(lib[^/(]+\.a)\(([^)]+)\)$", fn)
        pat = f"*{am.group(2)}:{am.group(3)}({name})" if am else f"*{os.path.basename(fn)}({name})"
        out.append((pat, size, 8 if addr % 8 == 0 else 4))
    return out

def pack(secs, caves, margin):
    hooks = [s for s in secs if "(.text.hooks)" in s[0]]
    rest = sorted([s for s in secs if "(.text.hooks)" not in s[0]], key=lambda s: -s[1])
    free = [[lo, hi, []] for lo, hi in caves]
    cur = [lo for lo, _ in caves]
    for s in hooks + rest:
        for ci, (lo, hi, lst) in enumerate(free):
            a = (cur[ci] + s[2] - 1) & ~(s[2] - 1)
            if a + s[1] + margin <= hi:
                lst.append(s[0]); cur[ci] = a + s[1]
                break
        else:
            raise SystemExit(f"no cave for {s[0]} ({s[1]} B)")
    return free

def write_ld(path, free):
    with open(path, "w") as f:
        f.write("ENTRY(JarMenuHook)\nMEMORY {\n")
        used = [(i, c) for i, c in enumerate(free) if c[2]]
        for i, (lo, hi, _) in used:
            f.write(f"  C{i} (rx) : ORIGIN = {lo:#x}, LENGTH = {hi - lo:#x}\n")
        f.write("}\nSECTIONS {\n")
        for i, (lo, hi, lst) in used:
            f.write(f"  .c{i} : {{\n")
            for p in lst:
                f.write(f"    KEEP({p})\n" if "(.text.hooks)" in p else f"    {p}\n")
            f.write(f"  }} > C{i}\n")
        f.write("  .orphan : { *(.text* .rodata*) }\n")
        f.write("  .data : { *(.data*) }\n  .bss : { *(.bss*) *(COMMON) }\n")
        f.write("  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) *(.ARM.attributes) }\n}\n")
        f.write("ASSERT(SIZEOF(.orphan) == 0, \"unplaced input sections\")\n")
        f.write("ASSERT(SIZEOF(.data) == 0 && SIZEOF(.bss) == 0, \"no writable sections allowed\")\n")
    return used

def main():
    if os.path.basename(OUT_PAC) in PROTECTED or os.path.abspath(OUT_PAC) == os.path.abspath(IN_PAC):
        raise SystemExit("refusing to overwrite a protected/input PAC")
    bd = os.path.join(HERE, "build", "pac")
    os.makedirs(bd, exist_ok=True)
    objs = []
    for s in SRC:
        o = os.path.join(bd, os.path.splitext(s)[0] + ".o")
        run([TC + "gcc", *CFLAGS, "-c", os.path.join(HERE, s), "-o", o])
        objs.append(o)
    for o in objs:
        sz = subprocess.check_output([TC + "size", o], text=True).split("\n")[1].split()
        assert sz[1] == "0" and sz[2] == "0", f"{o}: data/bss not zero: {sz}"

    # 1) measuring link into one big fake region -> exact post-gc input section sizes
    mld = os.path.join(bd, "measure.ld")
    open(mld, "w").write("MEMORY { M (rx) : ORIGIN = 0x80000000, LENGTH = 0x100000 }\n"
                         "SECTIONS { .text : { KEEP(*(.text.hooks)) *(.text* .rodata*) } > M\n"
                         " .data : { *(.data*) } > M  .bss : { *(.bss*) *(COMMON) } > M\n"
                         " /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) *(.ARM.attributes) } }\n")
    mmap = os.path.join(bd, "measure.map")
    run([TC + "gcc", *LFLAGS, "-T", mld, *objs, "-lgcc", "-o", os.path.join(bd, "measure.elf"), "-Wl,-Map," + mmap])
    secs = parse_map(mmap)
    total = sum(s[1] for s in secs)
    print(f"code+rodata: {total} B in {len(secs)} input sections")

    sys.path.insert(0, os.path.dirname(PAC_TOOL))
    import pac_tool
    raw = open(IN_PAC, "rb").read()
    ue = next(e for e in pac_tool.parse_pac(raw)["entries"] if e["id"] == "UserImg")
    base = bytes(raw[ue["offset"]:ue["offset"] + ue["size"]])
    caves = find_caves(base)
    print(f"caves: {len(caves)}, {sum(h - l for l, h in caves)} B free")

    # 2) pack + link; on a cave overflow (string merging, alignment) retry with a bigger margin
    elf = os.path.join(bd, "jar_runner.elf")
    for margin in (16, 64, 160, 400):
        free = pack(secs, caves, margin)
        used = write_ld(os.path.join(bd, "pack.ld"), free)
        r = subprocess.run([TC + "gcc", *LFLAGS, "-T", os.path.join(bd, "pack.ld"), *objs, "-lgcc", "-o", elf,
                            "-Wl,-Map," + os.path.join(bd, "pack.map")], capture_output=True, text=True)
        if r.returncode == 0:
            break
        print(f"  link failed with margin {margin}: {r.stderr.strip().splitlines()[-1] if r.stderr.strip() else '?'}")
    else:
        raise SystemExit(r.stderr)

    syms = {l.split()[2]: int(l.split()[0], 16)
            for l in subprocess.check_output([TC + "nm", elf], text=True).splitlines() if len(l.split()) == 3}
    for req in ("JarMenuHook", "JarMenuOrig", "JarLabelHook", "JarLabelOrig"):
        assert req in syms, f"missing symbol {req}"

    # 3) copy each output section into its cave; caves must be zero in the base
    img = bytearray(base)
    placed = []
    for i, (lo, hi, _) in used:
        bf = os.path.join(bd, f"c{i}.bin")
        run([TC + "objcopy", "-O", "binary", f"--only-section=.c{i}", elf, bf])
        data = open(bf, "rb").read()
        assert 0 < len(data) <= hi - lo, (hex(lo), len(data))
        assert not any(img[lo - B:lo - B + len(data)]), f"cave {lo:#x} not zero"
        img[lo - B:lo - B + len(data)] = data
        placed.append((lo, lo + len(data)))

    # Chain JarMenuHook / JarLabelHook onto firmware hook heads
    old_m = struct.unpack_from("<I", img, MENU_HEAD - B)[0]
    old_l = struct.unpack_from("<I", img, LABEL_HEAD - B)[0]
    struct.pack_into("<I", img, syms["JarMenuOrig"] - B, old_m)
    struct.pack_into("<I", img, syms["JarLabelOrig"] - B, old_l)
    struct.pack_into("<I", img, MENU_HEAD - B, syms["JarMenuHook"] | 1)
    struct.pack_into("<I", img, LABEL_HEAD - B, syms["JarLabelHook"] | 1)

    # Append item [6] ("מריץ JAR") to Tools menu (0x88140494 / 0x88D87BF0)
    assert struct.unpack_from("<I", img, TOOLS_CNT_VA - B)[0] == 6, "unexpected Tools menu count"
    assert not any(img[TOOLS_ITEM6_VA - B:TOOLS_ITEM6_VA - B + 0x28]), "Tools item[6] slot not zero"
    item6 = bytearray(img[TOOLS_ITEM1_VA - B:TOOLS_ITEM1_VA - B + 0x28])
    struct.pack_into("<I", item6, 0x00, JAR_MENU_ID)
    struct.pack_into("<I", item6, 0x14, JAR_LABEL_ID)
    img[TOOLS_ITEM6_VA - B:TOOLS_ITEM6_VA - B + 0x28] = item6
    struct.pack_into("<I", img, TOOLS_CNT_VA - B, 7)
    print(f"hooked Tools[6] id={JAR_MENU_ID:#x} label={JAR_LABEL_ID:#x}; menu={syms['JarMenuHook']|1:#x}->{old_m:#x}, label={syms['JarLabelHook']|1:#x}->{old_l:#x}")

    allowed = placed + [(MENU_HEAD, MENU_HEAD + 4), (LABEL_HEAD, LABEL_HEAD + 4),
                        (TOOLS_CNT_VA, TOOLS_CNT_VA + 4), (TOOLS_ITEM6_VA, TOOLS_ITEM6_VA + 0x28)]
    diff = [i for i in range(len(img)) if img[i] != base[i]]
    assert all(any(l <= B + i < h for l, h in allowed) for i in diff), "change outside caves"

    overlay_log = []
    for pa, pb in OVERLAYS:
        ra, rb = open(pa, "rb").read(), open(pb, "rb").read()
        ua = next(e for e in pac_tool.parse_pac(ra)["entries"] if e["id"] == "UserImg")
        ub = next(e for e in pac_tool.parse_pac(rb)["entries"] if e["id"] == "UserImg")
        xa, xb = ra[ua["offset"]:ua["offset"] + ua["size"]], rb[ub["offset"]:ub["offset"] + ub["size"]]
        assert len(xa) == len(xb) == len(img)
        pd = [i for i in range(len(xa)) if xa[i] != xb[i] and 0x88560000 <= B + i < 0x88570000]
        for i in pd:
            assert not any(l <= B + i < h for l, h in allowed), f"overlay {B + i:#x} hits jar_runner"
            assert img[i] == xa[i], f"overlay {B + i:#x}: input differs from {os.path.basename(pa)}"
            img[i] = xb[i]
        overlay_log.append(f"O {os.path.basename(pb)}: {len(pd)} bytes at " +
                           " ".join(sorted({f"{(B + i) & ~0xF:#010x}" for i in pd})))
        print(overlay_log[-1])
    print(f"placed {sum(h - l for l, h in placed)} B in {len(placed)} caves; {len(diff)} bytes changed")
    with open(os.path.join(bd, "PATCHES.txt"), "w") as f:
        for l, h in DR_CAVES:
            f.write(f"Z {l:#010x}..{h:#010x} native Diamond Rush cleared\n")
        for l, h in sorted(placed):
            f.write(f"J {l:#010x}..{h:#010x} jar_runner {h - l} B\n")
        for line in overlay_log:
            f.write(line + "\n")

    user = os.path.join(bd, "EXEC_USER_IMAGE_jar.bin")
    open(user, "wb").write(img)
    run([sys.executable, "-I", PAC_TOOL, "replace", IN_PAC, "UserImg", user, OUT_PAC])
    run([sys.executable, "-I", PAC_TOOL, "fixcrc", OUT_PAC])
    info = subprocess.check_output([sys.executable, "-I", PAC_TOOL, "info", OUT_PAC], text=True)
    print("\n".join(l for l in info.splitlines() if l.startswith(("File", "CRC"))))
    assert "CRC1: stored" in info and info.count("(OK)") >= 2, "CRC check failed"

if __name__ == "__main__":
    main()
