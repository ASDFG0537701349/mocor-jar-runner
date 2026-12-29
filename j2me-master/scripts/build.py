"""Project build: validate -> compile -> preverify -> validate classes -> package -> static tests."""
import argparse, json, re, shutil, sys, tempfile
from pathlib import Path
from classfile import ClassFile
from common import (J2Error, main_guard, load_yaml, jdk, api_classpath, run, open_jar, parse_manifest, sha256,
                    write_json, read_json, now)
from package import package
from preverify import preverify
from inspect_jar import analyze

def load_project(project):
    project = Path(project).resolve()
    conf = project / "project.yaml"
    if not conf.exists():
        raise J2Error(f"{project} has no project.yaml (create one with 'import' or 'new')")
    return project, load_yaml(conf)

def output_jar(project, conf=None):
    conf = conf or load_project(project)[1]
    return Path(project) / "build" / (re.sub(r"[^\w.-]+", "_", str(conf["name"])) + ".jar")

def keep_previous(project, jar):
    """Version the previous output instead of overwriting it."""
    if jar.exists():
        dest = Path(project) / "versions" / f"{jar.stem}-{sha256(jar)[:10]}.jar"
        dest.parent.mkdir(exist_ok=True)
        if not dest.exists():
            shutil.copy2(jar, dest)

def files_under(root):
    root = Path(root)
    return {f.relative_to(root).as_posix(): f for f in sorted(root.rglob("*")) if f.is_file()} if root.is_dir() else {}

def build(project):
    project, conf = load_project(project)
    jar = output_jar(project, conf)
    work, logs = project / "build" / "work", project / "logs"
    shutil.rmtree(work, ignore_errors=True)
    (work / "classes").mkdir(parents=True)
    result = {"started": now(), "project": str(project), "stages": {}, "warnings": [], "changes": {}}
    stage = lambda name, status, detail="": result["stages"].__setitem__(name, {"status": status, "detail": detail})
    try:
        # dependencies / base
        base, entries, manifest = None, {}, {}
        if conf.get("base_jar"):
            base = project / conf["base_jar"]
            origin = read_json(project / "original" / "origin.json")
            if origin and base.parent.name == "original" and sha256(base) != origin["sha256"]:
                raise J2Error("the preserved original JAR was modified (hash mismatch)")
            with open_jar(base) as z:
                entries = {i.filename: z.read(i) for i in z.infolist() if not i.is_dir()}
            manifest = parse_manifest(entries.get("META-INF/MANIFEST.MF", b""))
        if (project / "MANIFEST.MF").exists():
            manifest = parse_manifest((project / "MANIFEST.MF").read_bytes())
        for key, value in (conf.get("manifest") or {}).items():
            manifest.pop(key, None) if value is None else manifest.__setitem__(key, str(value))
        if not manifest:
            raise J2Error("no manifest: add MANIFEST.MF to the project")
        majors = [ClassFile(d).major for n, d in entries.items() if n.endswith(".class")]
        target = {45: "1.1", 46: "1.2"}.get(max(majors, default=47), "1.3")
        stage("dependency_validation", "PASS", f"base classes: {len(majors)}, javac target {target}")

        # compile only what the project replaces
        sources = [f for n, f in files_under(project / "src").items() if n.endswith(".java")]
        compiled = {}
        if sources:
            cp = ":".join(map(str, api_classpath()))
            listing = work / "sources.txt"
            listing.write_text("\n".join(f'"{s}"' for s in sources), encoding="utf-8")
            cmd = [jdk(8) / "bin" / "javac", "-J-Duser.language=en", "-encoding", conf.get("encoding", "UTF-8"),
                   "-source", "1.3", "-target", target, "-bootclasspath", cp, "-extdirs", "", "-Xlint:-options",
                   "-d", work / "classes", "-sourcepath", project / "src"]
            if base:
                cmd += ["-classpath", base]
            code, out = run(cmd + [f"@{listing}"], log=logs / "javac.log")
            if code:
                stage("compilation", "FAIL", out[-3000:])
                raise J2Error("compilation failed:\n" + out[-3000:])
            stage("compilation", "PASS", f"{len(sources)} source file(s)")
            replaced = sorted(files_under(work / "classes"))
            # A class that lands next to (not on top of) its original usually means a wrong `package` line.
            simple = {n.rsplit("/", 1)[-1]: n for n in entries if n.endswith(".class")}
            misplaced = [n for n in replaced if n not in entries and n.rsplit("/", 1)[-1] in simple]
            result["warnings"] += [f"{n} was added but the base has {simple[n.rsplit('/', 1)[-1]]}: check the package line"
                                   for n in misplaced]
            try:
                missing = preverify(work / "classes", work / "preverified", log=logs / "proguard.log", base=base,
                                    notes=result["warnings"])
            except J2Error as e:
                stage("preverification", "FAIL", str(e)[-3000:])
                raise
            if missing:
                stage("preverification", "FAIL", f"no stack map: {missing}")
                raise J2Error(f"preverification left methods without stack maps: {missing}")
            compiled = {n: f.read_bytes() for n, f in files_under(work / "preverified").items()}
            stage("preverification", "PASS", "ProGuard -microedition; stack maps present (not checked by a real KVM)")
        else:
            stage("compilation", "NOT RUN", "no sources in src/")
            stage("preverification", "NOT RUN", "no newly compiled classes")

        # overlay
        overlay = dict(compiled)
        overlay.update({n: f.read_bytes() for n, f in files_under(project / "patched").items()})
        overlay.update({n: f.read_bytes() for n, f in files_under(project / "res").items()})
        deleted = [n for n in conf.get("delete") or [] if entries.pop(n, None) is not None]
        result["changes"] = {"replaced": sorted(n for n in overlay if n in entries),
                             "added": sorted(n for n in overlay if n not in entries), "deleted": deleted}
        entries.update(overlay)

        bad = []
        for n, data in entries.items():
            if n.endswith(".class"):
                try:
                    cf = ClassFile(data)
                    if n in overlay and cf.major > 47:
                        bad.append(f"{n}: class version {cf.major} is too new for CLDC")
                except Exception as e:
                    bad.append(f"{n}: {e}")
        if bad:
            stage("class_validation", "FAIL", "; ".join(bad))
            raise J2Error("class validation failed: " + "; ".join(bad))
        stage("class_validation", "PASS", "parsed; bytecode verification happens at emulator load (-Xverify:all)")

        keep_previous(project, jar)
        result["warnings"] += package(entries, manifest, jar)
        stage("packaging", "PASS", jar.name)

        a = analyze(jar)
        errors = [c["message"] for c in a["manifest_checks"] if c["level"] == "ERROR"] + a["class_errors"]
        result["warnings"] += [c["message"] for c in a["manifest_checks"] if c["level"] == "WARNING"]
        unresolved = [c for c in a["non_platform_classes"]]
        if unresolved:
            result["warnings"].append(f"references classes outside the JAR and MIDP: {unresolved}")
        stage("manifest_and_static_tests", "FAIL" if errors else "PASS", "; ".join(errors))
        result.update(jar=str(jar), jar_sha256=sha256(jar), jar_size=jar.stat().st_size,
                      ok=not errors)
    except J2Error as e:
        result.update(ok=False, error=str(e))
        raise
    finally:
        write_json(project / "reports" / "build.json", result)
        with open(project / "history.jsonl", "a", encoding="utf-8") as f:
            f.write(json.dumps({"time": result["started"], "ok": result.get("ok", False),
                                "sha256": result.get("jar_sha256"), "changes": result["changes"]}) + "\n")
    return result

def main(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master build")
    p.add_argument("project")
    p.add_argument("--json", action="store_true")
    args = p.parse_args(argv)
    r = build(args.project)
    if args.json:
        print(json.dumps(r, indent=2, ensure_ascii=False))
    else:
        for name, s in r["stages"].items():
            print(f"{name}: {s['status']}")
        for w in r["warnings"]:
            print("warning:", w)
        print(f"output: {r['jar']} ({r['jar_size']} bytes, sha256 {r['jar_sha256']})")
    return 0 if r["ok"] else 1

if __name__ == "__main__":
    main_guard(main)
