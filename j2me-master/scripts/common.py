"""Shared helpers: paths, config, tool discovery, subprocess logging, hashing, errors."""
import datetime, hashlib, json, os, platform, subprocess, sys, zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOLS = Path(os.environ.get("J2ME_TOOLS") or ROOT / "tools")

class J2Error(Exception):
    """An expected failure with a message meant for the user."""

def load_yaml(path):
    import yaml
    with open(path, encoding="utf-8") as f:
        return yaml.safe_load(f) or {}

def defaults():
    return load_yaml(ROOT / "config" / "defaults.yaml")

def platform_key():
    system = {"Darwin": "macos", "Linux": "linux"}.get(platform.system(), platform.system().lower())
    machine = platform.machine().lower()
    return f"{system}-{'aarch64' if machine in ('arm64', 'aarch64') else machine}"

def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()

def jdk(version):
    base = TOOLS / f"jdk{version}"
    for javac in sorted(base.rglob("bin/javac")):
        return javac.parent.parent
    raise J2Error(f"JDK {version} is not installed; run scripts/setup.sh")

def java(version=8):
    return str(jdk(version) / "bin" / "java")

def tool_jar(name):
    path = TOOLS / "lib" / f"{name}.jar"
    if not path.exists():
        raise J2Error(f"{path.name} is missing; run scripts/setup.sh")
    return path

def api_classpath():
    """CLDC and MIDP first; emulator-provided vendor and optional-JSR classes last."""
    return [tool_jar(n) for n in ("cldcapi11", "midpapi20", "vendor-stubs")]

def sporeflower():
    for p in sorted((TOOLS / "sporeflower").rglob("sporeflower")):
        if p.is_file():
            return p
    raise J2Error("Sporeflower is not installed; run scripts/setup.sh")

def proguard_jar():
    for p in (TOOLS / "proguard").rglob("proguard.jar"):
        return p
    raise J2Error("ProGuard is not installed; run scripts/setup.sh")

def run(cmd, log=None, timeout=600, cwd=None):
    """Run a tool; keep its full output in `log`. Returns (exit_code, output)."""
    cmd = [str(c) for c in cmd]
    try:
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout, cwd=cwd)
        code, out = p.returncode, p.stdout.decode("utf-8", "replace")
    except subprocess.TimeoutExpired as e:
        code, out = 124, (e.stdout or b"").decode("utf-8", "replace") + f"\nTIMEOUT after {timeout}s"
    if log:
        Path(log).parent.mkdir(parents=True, exist_ok=True)
        Path(log).write_text("$ " + " ".join(cmd) + "\n" + out + f"\n[exit {code}]\n", encoding="utf-8")
    return code, out

def check_zip_names(z):
    """Refuse archive entries that would escape the extraction directory."""
    for name in z.namelist():
        parts = name.replace("\\", "/").split("/")
        if name.startswith("/") or ".." in parts or (parts and ":" in parts[0]):
            raise J2Error(f"unsafe path in archive: {name!r}")

def open_jar(path):
    path = Path(path)
    if not path.is_file():
        raise J2Error(f"no such file: {path}")
    try:
        z = zipfile.ZipFile(path)
    except zipfile.BadZipFile as e:
        raise J2Error(f"{path.name} is not a readable JAR: {e}")
    check_zip_names(z)
    return z

def parse_manifest(data):
    """Main section of a manifest/JAD: joins continuation lines, keeps order."""
    text = data.decode("utf-8-sig", "replace") if isinstance(data, bytes) else data
    out, last = {}, None
    for line in text.replace("\r\n", "\n").replace("\r", "\n").split("\n"):
        if not line:
            if out:
                break
            continue
        if line.startswith(" ") and last:
            out[last] += line[1:]
        elif ":" in line:
            last, value = line.split(":", 1)
            out[last] = value.lstrip(" ")
    return {k: v.strip() for k, v in out.items()}

def now():
    return datetime.datetime.now().astimezone().isoformat(timespec="seconds")

def write_json(path, data):
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

def read_json(path, default=None):
    p = Path(path)
    return json.loads(p.read_text(encoding="utf-8")) if p.exists() else default

def main_guard(fn):
    try:
        sys.exit(fn() or 0)
    except J2Error as e:
        print(f"error: {e}", file=sys.stderr)
        sys.exit(2)
    except subprocess.CalledProcessError as e:
        print(f"error: command failed ({e.returncode}): {' '.join(map(str, e.cmd))}", file=sys.stderr)
        sys.exit(2)
