"""Scenario runner: YAML/JSON steps -> real emulator, real screenshots, checks, baseline diff."""
import argparse, json, re, shutil, sys, time, uuid
from pathlib import Path
from PIL import Image
from common import J2Error, main_guard, load_yaml, defaults, sha256, write_json, read_json, now
from compare_images import compare
from capture import ocr
from run_emulator import Emulator, parse_resolution

STEPS = {"launch", "stop", "restart", "wait", "key", "keys", "long_key", "screenshot", "wait_change",
         "expect_change", "expect_same", "expect_terminated"}

def blank_color(path):
    with Image.open(path) as im:
        colors = im.convert("RGB").getcolors(2)
    return colors[0][1] if colors and len(colors) == 1 else None

def run_scenario(scenario_path, jar, out_dir, resolution=None, update_baseline=False, baseline_dir=None,
                 data_dir=None):
    sc = load_yaml(scenario_path)
    name = str(sc.get("name") or Path(scenario_path).stem).replace("/", "_")
    out_dir, jar = Path(out_dir).resolve(), Path(jar).resolve()
    run_id = time.strftime("%Y%m%d-%H%M%S-") + uuid.uuid4().hex[:6]
    current = out_dir / "current" / name
    baseline = Path(baseline_dir).resolve() if baseline_dir else out_dir / "baseline" / name
    failures, diffs = out_dir / "failures" / name, out_dir / "diff" / name
    for d in (current, failures, diffs):
        shutil.rmtree(d, ignore_errors=True)
    result = {"scenario": name, "run_id": run_id, "started": now(), "jar": str(jar), "jar_sha256": sha256(jar),
              "screenshots": [], "comparisons": {}, "checks": [], "keys": []}
    cfg = defaults() | (sc.get("settings") or {})
    emu = Emulator(jar, parse_resolution(resolution or sc.get("resolution")), data_dir,
                   out_dir.parent / "logs" / f"{name}.log", cfg)
    result["resolution"], result["resolution_assumed"] = emu.resolution, emu.assumed
    check = lambda status, what, detail="": result["checks"].append({"status": status, "check": what, "detail": detail})
    last_crc, pending_keys, started = None, [], False
    last_shot = [None]

    def grab(label, folder=current):
        shot = emu.screenshot(folder / f"{label}.png")
        return shot | {"name": label, "run_id": run_id, "jar_sha256": result["jar_sha256"], "time": now(),
                       "keys_so_far": list(result["keys"])}

    def record(label):
        shot = grab(label)
        write_json(Path(shot["file"]).with_suffix(".json"), shot)
        result["screenshots"].append(shot)
        # Apps often catch their own exceptions and just draw them; OCR is a hint, not proof.
        if shutil.which("tesseract"):
            try:
                seen = re.search(r"\w*(Exception|Error)\b.*", ocr(shot["file"]))
                if seen:
                    check("WARNING", f"{label}: text on screen looks like an error (OCR)", seen[0][:120])
            except J2Error as e:
                check("WARNING", f"{label}: OCR could not run", str(e))
        color = blank_color(shot["file"])
        if color is not None:
            check("WARNING", f"{label}: screen is a single colour", f"rgb{color}; may be intentional")
        return shot

    try:
        steps = sc.get("steps") or []
        for index, step in enumerate(steps, 1):
            step = step if isinstance(step, dict) else {step: None}
            (kind, value), = step.items()
            if kind not in STEPS:
                raise J2Error(f"step {index}: unknown step {kind!r}")
            if kind == "launch":
                if value and Path(value).name != jar.name:
                    check("WARNING", f"step {index}: launch argument ignored", f"the JAR under test is {jar.name}")
                emu.start()
                started = True
                time.sleep(cfg["boot_wait_ms"] / 1000)
                last_crc = record("00_launch")["frame_crc"]
            elif kind == "stop":
                emu.stop()
            elif kind == "restart":
                emu.stop()
                emu.start()
                time.sleep(cfg["boot_wait_ms"] / 1000)
            elif kind == "wait":
                time.sleep(int(value) / 1000)
            elif kind in ("key", "keys"):
                for key in value if kind == "keys" else [value]:
                    emu.key(key)
                    result["keys"].append(str(key))
            elif kind == "long_key":
                emu.key(value["key"], int(value.get("ms", 1000)))
                result["keys"].append(f"{value['key']}(long)")
            elif kind == "screenshot":
                shot = record(str(value))
                last_crc = shot["frame_crc"]
            elif kind in ("wait_change", "expect_change", "expect_same"):
                deadline = time.time() + (int(value or 0) / 1000 if kind == "wait_change" else 0)
                while True:
                    crc = grab("_probe")["frame_crc"]
                    if crc != last_crc or time.time() >= deadline:
                        break
                    time.sleep(0.1)
                changed = crc != last_crc
                ok = changed != (kind == "expect_same")
                check("PASS" if ok else "FAIL", f"step {index} {kind} after {result['keys'][-3:]}",
                      "screen changed" if changed else "screen did not change")
                if not ok:
                    result["screenshots"].append(grab(f"step{index}_{kind}", failures))
                last_crc = crc
            elif kind == "expect_terminated":
                ok = emu.status()["terminated"]
                check("PASS" if ok else "FAIL", f"step {index}: application exited")
            if emu.proc:
                st = emu.status()
                if not st["responsive"]:
                    raise J2Error(f"step {index}: the event thread stopped responding (hang)")
                if st["terminated"] and not any("expect_terminated" in (s if isinstance(s, dict) else {s: 1})
                                                for s in steps):
                    raise J2Error(f"step {index}: the application exited unexpectedly")
        if emu.proc:
            record("zz_final")
        check("PASS", "all steps executed")
    except J2Error as e:
        check("FAIL", "run", str(e))
        if emu.proc:
            try:
                result["screenshots"].append(grab("failure", failures))
            except J2Error:
                pass
    finally:
        problems = emu.log_problems() if started else []
        emu.close()
    (current / "_probe.png").unlink(missing_ok=True)
    result["launched"] = started
    result["log"] = str(emu.log_path)
    if problems:
        check("FAIL", "exceptions in the emulator log", "\n".join(problems))

    ignore = [tuple(r) for r in sc.get("ignore_regions") or []]
    for shot in result["screenshots"]:
        label = shot["name"]
        if Path(shot["file"]).parent != current:
            continue
        ref = baseline / f"{label}.png"
        if update_baseline:
            baseline.mkdir(parents=True, exist_ok=True)
            shutil.copy2(shot["file"], ref)
        elif ref.exists():
            result["comparisons"][label] = compare(ref, shot["file"], diffs / label, ignore) | {"baseline": str(ref)}
    worst = lambda values: next((s for s in ("FAIL", "WARNING", "PASS") if s in values), None)
    result["navigation"] = worst([c["status"] for c in result["checks"]])
    result["visual"] = ("BASELINE SAVED" if update_baseline else
                        worst([c["status"] for c in result["comparisons"].values()]) or "NOT RUN (no baseline)")
    result["status"] = "FAIL" if "FAIL" in (result["navigation"], result["visual"]) else \
        "WARNING" if "WARNING" in (result["navigation"], result["visual"]) else "PASS"
    write_json(out_dir.parent / "reports" / f"test_{name}.json", result)
    return result

def main(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master test")
    p.add_argument("target", help="project directory, or a JAR together with --scenario")
    p.add_argument("--scenario", action="append", help="default: every file in <project>/tests")
    p.add_argument("--jar", help="test this JAR instead of the project's build output (e.g. the original)")
    p.add_argument("--update-baseline", action="store_true")
    p.add_argument("--resolution")
    p.add_argument("--data", help="reuse RMS data from this directory (default: clean every scenario)")
    p.add_argument("--out", help="screenshots directory")
    p.add_argument("--json", action="store_true")
    args = p.parse_args(argv)
    target = Path(args.target)
    if (target / "project.yaml").exists():
        from build import output_jar
        jar = Path(args.jar) if args.jar else output_jar(target)
        last = read_json(target / "reports" / "build.json")
        if not args.jar and last and not last.get("ok"):
            raise J2Error("the last build failed; fix it first, or test an older JAR explicitly with --jar")
        scenarios = args.scenario or sorted(str(f) for f in (target / "tests").glob("*.y*ml"))
        out = Path(args.out or target / "screenshots")
    else:
        jar, scenarios, out = Path(args.jar or target), args.scenario, Path(args.out or "screenshots")
    if not jar.is_file():
        raise J2Error(f"no JAR at {jar}; build the project first")
    if not scenarios:
        raise J2Error("no scenarios: add YAML files to <project>/tests or pass --scenario")
    results = [run_scenario(s, jar, out, args.resolution, args.update_baseline, data_dir=args.data) for s in scenarios]
    if args.json:
        print(json.dumps(results, indent=2, ensure_ascii=False))
    else:
        for r in results:
            print(f"{r['scenario']}: {r['status']} (navigation {r['navigation']}, visual {r['visual']}, "
                  f"{len(r['screenshots'])} screenshots)")
            for c in r["checks"]:
                if c["status"] != "PASS":
                    print(f"  {c['status']} {c['check']}: {c['detail']}")
            for label, c in r["comparisons"].items():
                if c["status"] != "PASS":
                    print(f"  {c['status']} {label}: {c['changed_percent']}% changed, SSIM {c['ssim']}")
    return 1 if any(r["status"] == "FAIL" for r in results) else 0

if __name__ == "__main__":
    main_guard(main)
