"""One-shot screenshot of a JAR, and local OCR of a screenshot (tesseract, optional)."""
import argparse, shutil, subprocess, sys, tempfile, time
from pathlib import Path
from common import J2Error, main_guard, sha256, write_json, now
from run_emulator import Emulator, parse_resolution

def ocr(image, lang="eng"):
    if not shutil.which("tesseract"):
        raise J2Error("tesseract is not installed (macOS: brew install tesseract tesseract-lang)")
    from PIL import Image
    with tempfile.TemporaryDirectory() as tmp:
        big = Path(tmp) / "big.png"
        with Image.open(image) as im:
            im.convert("L").resize((im.width * 4, im.height * 4), Image.BICUBIC).save(big)
        p = subprocess.run(["tesseract", str(big), "stdout", "-l", lang, "--psm", "6"], capture_output=True, text=True)
    if p.returncode:
        raise J2Error("tesseract failed: " + p.stderr.strip())
    return p.stdout.strip()

def main(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master screenshot")
    p.add_argument("jar")
    p.add_argument("-o", "--out", default="screenshot.png")
    p.add_argument("--wait", type=int, default=None, help="ms after launch")
    p.add_argument("--resolution")
    args = p.parse_args(argv)
    emu = Emulator(args.jar, parse_resolution(args.resolution))
    try:
        emu.start()
        wait = args.wait if args.wait is not None else emu.cfg["boot_wait_ms"]
        time.sleep(wait / 1000)
        shot = emu.screenshot(args.out)
        problems = emu.log_problems()
    finally:
        emu.close()
    write_json(str(args.out) + ".json", shot | {"jar_sha256": sha256(args.jar), "time": now(), "waited_ms": wait,
                                                "problems": problems})
    print(f"{shot['file']} ({shot['resolution']}, {shot['frames']} frames)")
    for line in problems:
        print("problem:", line, file=sys.stderr)
    return 1 if problems else 0

def main_ocr(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master ocr")
    p.add_argument("image")
    p.add_argument("--lang", default="eng", help="tesseract languages, e.g. eng or heb+eng")
    args = p.parse_args(argv)
    print(ocr(args.image, args.lang))

if __name__ == "__main__":
    main_guard(main)
