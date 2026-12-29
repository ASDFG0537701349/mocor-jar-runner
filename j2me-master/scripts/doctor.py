"""Check that every tool the pipeline needs actually runs on this machine."""
import argparse, json, platform, shutil, sys
from common import (J2Error, main_guard, TOOLS, java, jdk, sporeflower, proguard_jar, tool_jar, run, platform_key)

def probe(name, fn, required=True):
    try:
        return {"name": name, "ok": True, "detail": fn(), "required": required}
    except (J2Error, OSError, ImportError) as e:
        return {"name": name, "ok": False, "detail": str(e), "required": required}

def first_line(cmd):
    code, out = run(cmd, timeout=60)
    if code:
        raise J2Error(out.strip()[-300:])
    return out.strip().splitlines()[0]

def need(path):
    if not path.exists():
        raise J2Error(f"missing {path}; run scripts/setup.sh")
    return str(path)

def module(name):
    return getattr(__import__(name), "__version__", "installed")

def tesseract():
    if not shutil.which("tesseract"):
        raise J2Error("not installed (only needed for 'ocr')")
    _, out = run(["tesseract", "--list-langs"])
    return "languages: " + ", ".join(out.split()[out.split().index("available") + 3:]) if "available" in out else out.strip()

def checks():
    return [
        {"name": "platform", "ok": True, "detail": f"{platform_key()} python {platform.python_version()}", "required": True},
        probe("JDK 8 (compile, emulator)", lambda: first_line([jdk(8) / "bin" / "javac", "-version"])),
        probe("JDK 17 (vineflower, proguard)", lambda: first_line([java(17), "-version"])),
        probe("sporeflower", lambda: first_line([sporeflower(), "--version"])),
        probe("cfr", lambda: str(tool_jar("cfr"))),
        probe("vineflower", lambda: str(tool_jar("vineflower"))),
        probe("procyon", lambda: str(tool_jar("procyon"))),
        probe("CLDC 1.1 API", lambda: str(tool_jar("cldcapi11"))),
        probe("MIDP 2.0 API", lambda: str(tool_jar("midpapi20"))),
        probe("ProGuard (preverifier)", lambda: str(proguard_jar())),
        probe("FreeJ2ME-Plus core", lambda: need(TOOLS / "freej2me-classes" / "org" / "recompile" / "mobile" / "MobilePlatform.class")),
        probe("automation harness", lambda: need(TOOLS / "harness-classes" / "J2MRunner.class")),
        probe("Pillow", lambda: module("PIL")), probe("numpy", lambda: module("numpy")),
        probe("PyYAML", lambda: module("yaml")),
        probe("tesseract (optional)", tesseract, required=False),
    ]

def main(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master doctor")
    p.add_argument("--json", action="store_true")
    args = p.parse_args(argv)
    results = checks()
    if args.json:
        print(json.dumps(results, indent=2))
    else:
        for r in results:
            print(f"{'OK  ' if r['ok'] else 'FAIL' if r['required'] else 'MISS'} {r['name']}: {r['detail']}")
    return 0 if all(r["ok"] or not r["required"] for r in results) else 1

if __name__ == "__main__":
    main_guard(main)
