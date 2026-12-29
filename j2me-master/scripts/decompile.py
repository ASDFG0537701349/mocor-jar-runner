"""Decompile with several engines, keep every output, pick the best one per class and
report what cannot be trusted (compile check of each engine's output)."""
import argparse, json, re, shutil, sys, tempfile
from pathlib import Path
from common import J2Error, main_guard, java, jdk, tool_jar, api_classpath, sporeflower, run, open_jar, write_json, sha256, now
from classfile import ClassFile

ENGINES = ("sporeflower", "cfr", "vineflower", "procyon")
BROKEN = re.compile(r"Unable to fully structure|This method has failed to decompile|\$VF: Couldn't be decompiled|"
                    r"\$FF: Couldn't be decompiled|This method could not be decompiled|An error occurred while decompiling|"
                    r"Could not decompile|WARNING - void declaration|\*\* GOTO")

def command(engine, jar, out):
    if engine == "sporeflower":
        return [sporeflower(), jar, "-o", out]
    if engine == "cfr":
        return [java(8), "-jar", tool_jar("cfr"), jar, "--outputdir", out, "--silent", "true"]
    if engine == "vineflower":
        return [java(17), "-jar", tool_jar("vineflower"), jar, out]
    return [java(8), "-jar", tool_jar("procyon"), "-jar", jar, "-o", out]

def compile_errors(found, jar, work):
    """javac errors per class, compiling against the original JAR. javac stops attributing some
    files once others fail, so drop the failing files and repeat until the rest is clean; a
    class only counts if its .class appears under the right name."""
    cp = ":".join(map(str, api_classpath()))
    errors, pending = {}, {cls: f.resolve() for cls, f in found.items()}
    for attempt in range(20):
        if not pending:
            break
        listing, classes = work / "sources.txt", work / f"classes{attempt}"
        listing.write_text("\n".join(f'"{f}"' for f in pending.values()))
        classes.mkdir()
        code, out = run([jdk(8) / "bin" / "javac", "-J-Duser.language=en", "-Xmaxerrs", "10000", "-nowarn",
                         "-encoding", "UTF-8", "-source", "1.3", "-target", "1.3", "-bootclasspath", cp,
                         "-extdirs", "", "-classpath", jar, "-implicit:none", "-d", classes, f"@{listing}"])
        by_file = {}
        for m in re.finditer(r"^(.+?\.java):\d+: error: (.*)$", out, re.M):
            by_file.setdefault(Path(m[1]).resolve(), []).append(m[2])
        failed = [cls for cls, f in pending.items() if f in by_file]
        if not failed:
            for cls in pending:
                if code:
                    errors[cls] = [out.strip()[-300:]]
                elif not (classes / f"{cls}.class").exists():
                    errors[cls] = ["compiles to a different class name or package"]
            break
        for cls in failed:
            errors[cls] = by_file[pending.pop(cls)]
    else:
        errors.update({cls: ["not checked: too many dependent errors"] for cls in pending})
    return errors

def fix_default_package(target, tops):
    """Sporeflower writes default-package classes into a made-up `defaultpkg` package."""
    fake = target / "defaultpkg"
    if not fake.is_dir() or any(c.startswith("defaultpkg/") for c in tops):
        return
    for f in target.rglob("*.java"):
        text = f.read_text(encoding="utf-8")
        f.write_text(re.sub(r"^(package defaultpkg;|import defaultpkg\.[\w$]+;)\n", "", text, flags=re.M)
                     .replace("defaultpkg.", ""), encoding="utf-8")
    for f in fake.glob("*.java"):
        f.rename(target / f.name)

def decompile(jar, out, engines=ENGINES):
    jar, out = Path(jar).resolve(), Path(out).resolve()
    with open_jar(jar) as z:
        tops, majors = [], set()
        for n in z.namelist():
            if n.endswith(".class"):
                majors.add(ClassFile(z.read(n)).major)
                if "$" not in n:
                    tops.append(n[:-6])
    if not tops:
        raise J2Error("the JAR contains no classes")
    results, logs = {}, out / "logs"
    for engine in engines:
        target = out / engine
        shutil.rmtree(target, ignore_errors=True)
        target.mkdir(parents=True)
        code, _ = run(command(engine, jar, target), log=logs / f"{engine}.log", timeout=600)
        fix_default_package(target, tops)
        found = {}
        for f in target.rglob("*.java"):
            rel = f.relative_to(target).as_posix()[:-5]
            key = next((c for c in tops if rel == c or rel.endswith("/" + c)), None)
            if key:
                found[key] = f
        with tempfile.TemporaryDirectory() as work:
            errors = compile_errors(found, jar, Path(work))
        results[engine] = {"exit": code, "classes": {}}
        for cls in tops:
            f = found.get(cls)
            if not f:
                results[engine]["classes"][cls] = {"status": "missing"}
                continue
            markers = len(BROKEN.findall(f.read_text(encoding="utf-8", errors="replace")))
            errs = errors.get(cls, [])
            status = "broken" if markers else "compile_errors" if errs else "compiles"
            results[engine]["classes"][cls] = {"status": status, "file": str(f), "errors": errs[:5], "markers": markers}
    rank = {"compiles": 0, "compile_errors": 1, "broken": 2, "missing": 3}
    best = out / "best"
    shutil.rmtree(best, ignore_errors=True)
    chosen = {}
    for cls in tops:
        options = [(rank[results[e]["classes"][cls]["status"]], len(results[e]["classes"][cls].get("errors", [])), i, e)
                   for i, e in enumerate(engines)]
        _, _, _, engine = min(options)
        info = results[engine]["classes"][cls]
        chosen[cls] = {"engine": engine, "status": info["status"]}
        if "file" in info:
            dest = best / f"{cls}.java"
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(info["file"], dest)
    report = {"generated": now(), "jar_sha256": sha256(jar), "class_majors": sorted(majors),
              "summary": {e: {s: sum(c["status"] == s for c in r["classes"].values()) for s in rank} | {"exit": r["exit"]}
                          for e, r in results.items()},
              "chosen": chosen, "engines": results}
    write_json(out / "decompile.json", report)
    return report

def main(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master decompile")
    p.add_argument("jar", help="a JAR or a project directory")
    p.add_argument("-o", "--out")
    p.add_argument("--engine", choices=ENGINES, action="append", help="default: all four")
    p.add_argument("--json", action="store_true")
    args = p.parse_args(argv)
    src = Path(args.jar)
    if (src / "project.yaml").exists():
        from common import load_yaml
        out, src = Path(args.out or src / "decompiled"), src / load_yaml(src / "project.yaml")["base_jar"]
    else:
        out = Path(args.out or Path("reports") / src.stem / "decompiled")
    r = decompile(src, out, tuple(args.engine) if args.engine else ENGINES)
    if args.json:
        print(json.dumps(r, indent=2))
    else:
        for e, s in r["summary"].items():
            print(f"{e:12s} {s}")
        bad = [c for c, v in r["chosen"].items() if v["status"] != "compiles"]
        print(f"best sources: {out / 'best'}; classes not reliably recovered: {', '.join(bad) or 'none'}")
        print("'compiles' means javac accepts it, not that it behaves like the original.")
    return 1 if all(v["status"] == "missing" for v in r["chosen"].values()) else 0

if __name__ == "__main__":
    main_guard(main)
