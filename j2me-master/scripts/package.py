"""Deterministic JAR + JAD packaging with a correctly wrapped manifest."""
import argparse, re, sys, zipfile
from pathlib import Path
from common import J2Error, main_guard, parse_manifest

SIGNATURE_FILE = re.compile(r"META-INF/[^/]+\.(SF|RSA|DSA|EC)$", re.I)
SIGNATURE_ATTR = re.compile(r"MIDlet-(Jar-RSA-SHA1|Certificate-\d+-\d+)$")

def wrap(key, value):
    """One header as CRLF lines of at most 72 bytes, never splitting a UTF-8 character."""
    line, used, out = [], 0, []
    for ch in f"{key}: {value}":
        n = len(ch.encode("utf-8"))
        if used + n > 70:
            out.append("".join(line))
            line, used = [" "], 1
        line.append(ch)
        used += n
    out.append("".join(line))
    return "".join(x + "\r\n" for x in out)

def manifest_bytes(attrs):
    attrs = {k: v for k, v in attrs.items() if not SIGNATURE_ATTR.match(k)}
    attrs = {"Manifest-Version": attrs.pop("Manifest-Version", "1.0"), **attrs}
    return ("".join(wrap(k, v) for k, v in attrs.items()) + "\r\n").encode("utf-8")

def package(entries, manifest, out_jar):
    """entries: {archive path: bytes}. Returns warnings."""
    out_jar = Path(out_jar)
    out_jar.parent.mkdir(parents=True, exist_ok=True)
    warnings, keep = [], {}
    for name, data in entries.items():
        if name.upper() == "META-INF/MANIFEST.MF" or name.endswith("/") or name.rsplit("/", 1)[-1] == ".DS_Store" \
                or name.startswith("__MACOSX/"):
            continue
        if SIGNATURE_FILE.match(name):
            warnings.append(f"removed stale signature file {name}")
            continue
        keep[name] = data
    if any(SIGNATURE_ATTR.match(k) for k in manifest):
        warnings.append("removed MIDlet signature attributes: the original signature no longer applies")
    def info(name):
        i = zipfile.ZipInfo(name, date_time=(2000, 1, 1, 0, 0, 0))
        i.compress_type, i.external_attr = zipfile.ZIP_DEFLATED, 0o644 << 16
        return i
    with zipfile.ZipFile(out_jar, "w") as z:
        z.writestr(info("META-INF/MANIFEST.MF"), manifest_bytes(manifest))
        for name in sorted(keep):
            z.writestr(info(name), keep[name])
    jad = {k: v for k, v in manifest.items()
           if k.startswith(("MIDlet-", "MicroEdition-", "Nokia-")) and not SIGNATURE_ATTR.match(k)}
    jad["MIDlet-Jar-Size"], jad["MIDlet-Jar-URL"] = str(out_jar.stat().st_size), out_jar.name
    out_jar.with_suffix(".jad").write_bytes("".join(f"{k}: {v}\r\n" for k, v in jad.items()).encode("utf-8"))
    return warnings

def main(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master package")
    p.add_argument("directory", help="unpacked JAR tree containing META-INF/MANIFEST.MF")
    p.add_argument("out_jar")
    args = p.parse_args(argv)
    root = Path(args.directory)
    mf = root / "META-INF" / "MANIFEST.MF"
    if not mf.exists():
        raise J2Error(f"{mf} not found")
    entries = {f.relative_to(root).as_posix(): f.read_bytes() for f in sorted(root.rglob("*")) if f.is_file()}
    for w in package(entries, parse_manifest(mf.read_bytes()), args.out_jar):
        print("warning:", w)
    print(f"wrote {args.out_jar} and {Path(args.out_jar).with_suffix('.jad')}")

if __name__ == "__main__":
    main_guard(main)
