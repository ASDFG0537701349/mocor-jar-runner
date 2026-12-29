"""Download, checksum-verify, unpack and build the pinned tools."""
import json, shutil, subprocess, sys, tarfile, urllib.request, zipfile
from pathlib import Path
from common import ROOT, TOOLS, load_yaml, platform_key, sha256, jdk, J2Error, main_guard

LOCK = ROOT / "config" / "tools.lock.json"

def fetch(name, url, expected, lock):
    dest = TOOLS / "downloads" / url.rsplit("/", 1)[1].replace("%2B", "+")
    dest.parent.mkdir(parents=True, exist_ok=True)
    if not dest.exists():
        print(f"download {name}: {url}")
        tmp = dest.with_name(dest.name + ".part")
        with urllib.request.urlopen(url, timeout=120) as r, open(tmp, "wb") as f:
            shutil.copyfileobj(r, f)
        tmp.rename(dest)
    got, want = sha256(dest), expected or lock.get(url)
    if want and got != want:
        dest.unlink()
        raise J2Error(f"checksum mismatch for {name}: expected {want}, got {got}")
    lock[url] = got
    return dest

def unpack(archive, out):
    if out.exists():
        return
    tmp = out.with_name(out.name + ".part")
    shutil.rmtree(tmp, ignore_errors=True)
    tmp.mkdir(parents=True)
    if archive.name.endswith(".zip"):
        with zipfile.ZipFile(archive) as z:
            z.extractall(tmp)
    else:
        with tarfile.open(archive) as t:
            t.extractall(tmp, filter="data") if hasattr(tarfile, "data_filter") else t.extractall(tmp)
    tmp.rename(out)

def build_emulator(commit):
    """FreeJ2ME-Plus (GPL-3.0) from the pinned commit, then our automation harness against it."""
    src, classes = TOOLS / "freej2me-src", TOOLS / "freej2me-classes"
    if not (src / ".git").exists():
        subprocess.run(["git", "clone", "--quiet", "https://github.com/TASEmulators/freej2me-plus", str(src)], check=True)
    subprocess.run(["git", "-C", str(src), "checkout", "--quiet", commit], check=True)
    stamp = classes / ".commit"
    javac = jdk(8) / "bin" / "javac"
    if not stamp.exists() or stamp.read_text() != commit:
        shutil.rmtree(classes, ignore_errors=True)
        classes.mkdir(parents=True)
        listing = TOOLS / "freej2me-sources.txt"
        listing.write_text("\n".join(str(p) for p in sorted((src / "src").rglob("*.java"))))
        print("compiling FreeJ2ME-Plus")
        subprocess.run([str(javac), "-nowarn", "-encoding", "UTF-8", "-d", str(classes), f"@{listing}"], check=True)
        for extra in ("resources", "META-INF"):
            if (src / extra).is_dir():
                shutil.copytree(src / extra, classes if extra == "resources" else classes / extra, dirs_exist_ok=True)
        stamp.write_text(commit)
    out = TOOLS / "harness-classes"
    out.mkdir(exist_ok=True)
    subprocess.run([str(javac), "-encoding", "UTF-8", "-cp", str(classes), "-d", str(out),
                    str(ROOT / "harness" / "J2MRunner.java")], check=True)

def build_vendor_stubs():
    """Vendor / optional-JSR classes, taken from the emulator build, so code using them compiles.
    They are the emulator's re-implementations: signatures can differ from a vendor's real SDK."""
    classes = TOOLS / "freej2me-classes"
    with zipfile.ZipFile(TOOLS / "lib" / "cldcapi11.jar") as a, zipfile.ZipFile(TOOLS / "lib" / "midpapi20.jar") as b:
        standard = set(a.namelist()) | set(b.namelist())
    with zipfile.ZipFile(TOOLS / "lib" / "vendor-stubs.jar", "w") as z:
        for f in sorted(classes.rglob("*.class")):
            name = f.relative_to(classes).as_posix()
            if name.startswith(("com/", "javax/microedition/", "javax/bluetooth/", "javax/wireless/", "mmpp/")) \
                    and name not in standard:
                z.write(f, name)

def main():
    cfg, key = load_yaml(ROOT / "config" / "tools.yaml"), platform_key()
    lock = json.loads(LOCK.read_text()) if LOCK.exists() else {}
    try:
        for name in ("jdk8", "jdk17", "sporeflower"):
            entry = cfg[name].get(key)
            if not entry:
                raise J2Error(f"no pinned {name} build for platform {key}; add one to config/tools.yaml")
            unpack(fetch(name, entry["url"], entry.get("sha256"), lock), TOOLS / name)
        unpack(fetch("proguard", cfg["proguard"]["url"], None, lock), TOOLS / "proguard")
        (TOOLS / "lib").mkdir(exist_ok=True)
        for name, url in cfg["jars"].items():
            shutil.copy2(fetch(name, url, None, lock), TOOLS / "lib" / f"{name}.jar")
    finally:
        LOCK.write_text(json.dumps(lock, indent=1, sort_keys=True) + "\n")
    build_emulator(cfg["freej2me_commit"])
    build_vendor_stubs()
    print("setup complete")

if __name__ == "__main__":
    main_guard(main)
