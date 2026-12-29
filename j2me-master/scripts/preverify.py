"""CLDC preverification with ProGuard -microedition, plus a check that stack maps exist."""
import argparse, re, shutil, sys, tempfile, zipfile
from pathlib import Path
from classfile import ClassFile
from common import J2Error, main_guard, java, api_classpath, proguard_jar, run

def missing_stackmaps(classes_dir):
    """Methods with branches or handlers in pre-Java-6 classes that carry no StackMap."""
    out = []
    for f in sorted(Path(classes_dir).rglob("*.class")):
        cf = ClassFile(f.read_bytes())
        out += [f"{cf.name}.{m['name']}{m['desc']}" for m in cf.methods
                if (m["branches"] or m["handlers"]) and not m["stackmap"]]
    return out

def preverify(in_dir, out_dir, extra_libs=(), log=None, base=None, notes=None):
    """Preverify every .class under in_dir into out_dir. With `base`, the rest of that JAR is
    read too, so the class hierarchy and member references are checked against the real mix,
    but only in_dir's classes are written."""
    in_dir, out_dir = Path(in_dir).resolve(), Path(out_dir).resolve()
    if not list(in_dir.rglob("*.class")):
        raise J2Error(f"no .class files in {in_dir}")
    with tempfile.TemporaryDirectory() as tmp:
        jar_out = Path(tmp) / "out.jar"
        q = lambda p: f'"{p}"'
        conf = [f"-injars {q(in_dir)}(**.class)", f"-outjars {q(jar_out)}"]
        wanted = [f.relative_to(in_dir).as_posix() for f in in_dir.rglob("*.class")]
        if base:
            conf.insert(1, f"-injars {q(base)}({','.join('!' + n for n in wanted)},**.class)")
        conf += [f"-libraryjars {q(j)}" for j in api_classpath()]
        conf += [f"-libraryjars {q(p)}" + (f"({flt})" if flt else "") for p, flt in extra_libs]
        conf += ["-dontshrink", "-dontoptimize", "-dontobfuscate", "-microedition", "-keepattributes *",
                 "-forceprocessing", "-ignorewarnings"]
        cfg = Path(tmp) / "preverify.pro"
        cfg.write_text("\n".join(conf) + "\n")
        code, out = run([java(17), "-jar", proguard_jar(), f"@{cfg}"], log=log)
        if code or not jar_out.exists():
            raise J2Error("preverification failed:\n" + out[-3000:])
        # Warnings are fatal only when they involve a class being written: those are real link
        # errors in the change. Gaps elsewhere in the original (absent vendor APIs) are passed on.
        names = [n[:-6].replace("/", ".") for n in wanted]
        fatal, other = [], 0
        for line in out.splitlines():
            if not line.startswith("Warning: "):
                continue
            subject = line[9:].split(":", 1)[0].strip()
            target = re.search(r"in (?:program|library) class (\S+)$", line)
            if "can't find" in line and (subject in names or (target and target[1] in names)):
                fatal.append(line)
            elif "can't find" in line:
                other += 1
        if fatal:
            raise J2Error("preverification: the changed classes do not link:\n" + "\n".join(fatal[:30]))
        if other and notes is not None:
            notes.append(f"{other} unresolved reference(s) elsewhere in the base JAR (see logs/proguard.log)")
        shutil.rmtree(out_dir, ignore_errors=True)
        with zipfile.ZipFile(jar_out) as z:
            z.extractall(out_dir, [n for n in z.namelist() if n in wanted])
    return missing_stackmaps(out_dir)

def main(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master preverify")
    p.add_argument("classes_dir")
    p.add_argument("out_dir")
    p.add_argument("--lib", action="append", default=[])
    args = p.parse_args(argv)
    missing = preverify(args.classes_dir, args.out_dir, [(x, None) for x in args.lib])
    print(f"preverified into {args.out_dir}; methods lacking a stack map: {missing or 'none'}")
    return 1 if missing else 0

if __name__ == "__main__":
    main_guard(main)
