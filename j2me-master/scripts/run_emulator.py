"""Drive the headless emulator harness; `run` executes a command script (file or stdin)."""
import argparse, json, queue, re, shutil, subprocess, sys, tempfile, threading, time
from pathlib import Path
from common import TOOLS, J2Error, main_guard, java, defaults
from inspect_jar import analyze

KEYS = ["UP", "DOWN", "LEFT", "RIGHT", "OK", "BACK", "SOFT_LEFT", "SOFT_RIGHT", *"0123456789", "STAR", "HASH"]
CRASH = re.compile(r"\[UNCAUGHT\]|^Exception in thread|java\.lang\.\w*(Error|Exception)\b|Error Running Jar|"
                   r"Failed to load Jar|Error in event thread|VerifyError|OutOfMemoryError")

class Emulator:
    def __init__(self, jar, resolution=None, data_dir=None, log=None, cfg=None):
        self.jar, self.cfg = Path(jar).resolve(), cfg or defaults()
        if not self.jar.is_file():
            raise J2Error(f"no such file: {self.jar}")
        self.assumed = False
        if not resolution:
            found = analyze(self.jar)["expected_resolution"]
            self.assumed = found == "Unknown"
            resolution = self.cfg["fallback_resolution"] if self.assumed else found
        self.resolution = [int(resolution[0]), int(resolution[1])]
        if not all(16 <= v <= 2048 for v in self.resolution):
            raise J2Error(f"bad resolution {self.resolution}")
        self._tmp = None if data_dir else tempfile.TemporaryDirectory(prefix="j2me-data-")
        self.data_dir = Path(data_dir or self._tmp.name).resolve()
        self.data_dir.mkdir(parents=True, exist_ok=True)
        self.log_path = Path(log or self.data_dir / "emulator.log").resolve()
        self.proc = None

    def start(self):
        classes, harness = TOOLS / "freej2me-classes", TOOLS / "harness-classes"
        if not (harness / "J2MRunner.class").exists():
            raise J2Error("the emulator is not built; run scripts/setup.sh")
        self.log_path.parent.mkdir(parents=True, exist_ok=True)
        self.log = open(self.log_path, "wb")
        offline = [f"-D{k}={v}" for k, v in (("http.proxyHost", "127.0.0.1"), ("http.proxyPort", "9"),
                   ("https.proxyHost", "127.0.0.1"), ("https.proxyPort", "9"),
                   ("socksProxyHost", "127.0.0.1"), ("socksProxyPort", "9"), ("http.nonProxyHosts", ""))] \
            if self.cfg.get("block_network", True) else []
        self.proc = subprocess.Popen(
            [java(8), *offline, "-Djava.awt.headless=true", "-Dfile.encoding=ISO_8859_1", "-Xverify:all",
             f"-Xmx{self.cfg['heap_mb']}m", "-cp", f"{harness}:{classes}", "J2MRunner",
             str(self.resolution[0]), str(self.resolution[1]), str(self.data_dir)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log, cwd=self.data_dir)
        self.replies = queue.Queue()
        self._reader = threading.Thread(target=self._read, daemon=True)
        self._reader.start()
        self._reply(30)
        self.command(f"launch {self.jar}")
        return self

    def _read(self):
        for raw in self.proc.stdout:
            line = raw.decode("utf-8", "replace").rstrip("\n")
            if line.startswith("@@ "):
                self.replies.put(line[3:])
        self.replies.put(None)

    def _reply(self, timeout):
        try:
            line = self.replies.get(timeout=timeout)
        except queue.Empty:
            raise J2Error(f"emulator hang: no reply within {timeout}s (see {self.log_path})")
        if line is None:
            raise J2Error(f"emulator exited unexpectedly (see {self.log_path})")
        status, _, text = line.partition(" ")
        if status != "OK":
            raise J2Error(f"emulator: {text}")
        return text

    def command(self, line):
        if not self.proc or self.proc.poll() is not None:
            raise J2Error("the emulator is not running")
        try:
            self.proc.stdin.write((line + "\n").encode("utf-8"))
            self.proc.stdin.flush()
        except BrokenPipeError:
            raise J2Error(f"emulator exited unexpectedly (see {self.log_path})")
        return self._reply(self.cfg["step_timeout_ms"] / 1000)

    def key(self, name, hold_ms=None, settle_ms=None):
        name = str(name).upper()
        if name not in KEYS + ["FIRE", "POUND"] and not name.startswith("RAW:"):
            raise J2Error(f"unknown key {name}; use {' '.join(KEYS)} or RAW:<code>")
        self.command(f"down {name}")
        time.sleep((hold_ms or self.cfg["key_hold_ms"]) / 1000)
        self.command(f"up {name}")
        time.sleep((self.cfg["after_key_ms"] if settle_ms is None else settle_ms) / 1000)

    def screenshot(self, path):
        path = Path(path).resolve()
        path.parent.mkdir(parents=True, exist_ok=True)
        size, digest, frames = self.command(f"shot {path}").split()
        return {"file": str(path), "resolution": size, "frame_crc": digest, "frames": int(frames.split("=")[1])}

    def status(self):
        d = dict(kv.split("=", 1) for kv in self.command("status").split(" "))
        return {"terminated": d["terminated"] == "true", "responsive": d["responsive"] == "true",
                "uncaught": int(d["uncaught"]), "frames": int(d["frames"]), "screen": d["screen"]}

    def log_problems(self):
        if not self.log_path.exists():
            return []
        lines = self.log_path.read_text(encoding="utf-8", errors="replace").splitlines()
        return [l.strip() for l in lines if CRASH.search(l)][:20]

    def stop(self):
        if self.proc and self.proc.poll() is None:
            try:
                self.proc.stdin.write(b"quit\n")
                self.proc.stdin.flush()
                self.proc.wait(timeout=5)
            except (BrokenPipeError, subprocess.TimeoutExpired):
                self.proc.kill()
                self.proc.wait()
        if self.proc:
            self._reader.join(timeout=5)
            self.proc.stdout.close()
            try:
                self.proc.stdin.close()
            except BrokenPipeError:
                pass
            self.log.close()
        self.proc = None

    def close(self):
        self.stop()
        if self._tmp:
            self._tmp.cleanup()

def parse_resolution(text):
    if not text:
        return None
    m = re.fullmatch(r"(\d+)[x,](\d+)", text)
    if not m:
        raise J2Error("resolution must look like 240x320")
    return [int(m[1]), int(m[2])]

def main(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master run", description="Commands, one per line: launch | wait <ms> | "
                                "key <NAME> [hold_ms] | screenshot <name> | status | restart | stop")
    p.add_argument("jar")
    p.add_argument("--script", help="command file (default: stdin)")
    p.add_argument("--resolution")
    p.add_argument("--data", help="persistent RMS directory (default: fresh temporary one)")
    p.add_argument("--clean", action="store_true", help="empty --data before starting")
    p.add_argument("--out", default="screenshots/run", help="where screenshots go")
    args = p.parse_args(argv)
    if args.clean and args.data:
        shutil.rmtree(Path(args.data) / "rms", ignore_errors=True)
    emu = Emulator(args.jar, parse_resolution(args.resolution), args.data, Path(args.out) / "emulator.log")
    src = open(args.script, encoding="utf-8") if args.script else sys.stdin
    try:
        for n, line in enumerate(src, 1):
            w = line.split()
            if not w or w[0].startswith("#"):
                continue
            if w[0] == "launch":
                emu.start()
                print(f"launched at {emu.resolution[0]}x{emu.resolution[1]}" + (" (assumed)" if emu.assumed else ""))
            elif w[0] == "wait" and len(w) == 2:
                time.sleep(int(w[1]) / 1000)
            elif w[0] == "key" and len(w) in (2, 3):
                emu.key(w[1], int(w[2]) if len(w) == 3 else None)
            elif w[0] == "screenshot" and len(w) == 2:
                print(emu.screenshot(Path(args.out) / f"{Path(w[1]).name}.png")["file"])
            elif w[0] == "status":
                print(json.dumps(emu.status()))
            elif w[0] == "restart":
                emu.stop()
                emu.start()
            elif w[0] == "stop":
                emu.stop()
            else:
                raise J2Error(f"line {n}: cannot parse {line.strip()!r}")
            sys.stdout.flush()
        problems = emu.log_problems()
    finally:
        emu.close()
    for line in problems:
        print("problem:", line, file=sys.stderr)
    return 1 if problems else 0

if __name__ == "__main__":
    main_guard(main)
