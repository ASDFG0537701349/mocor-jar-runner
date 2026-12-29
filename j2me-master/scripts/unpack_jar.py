"""Safe extraction, and `import`: an isolated, versioned project around an original JAR."""
import argparse, shutil, sys
from pathlib import Path
from common import J2Error, main_guard, open_jar, parse_manifest, sha256, write_json, now
from inspect_jar import inspect_to

def unpack(jar, out):
    out = Path(out)
    if out.exists() and any(out.iterdir()):
        raise J2Error(f"{out} is not empty")
    with open_jar(jar) as z:
        z.extractall(out)
    return out

def import_jar(jar, project):
    jar, project = Path(jar).resolve(), Path(project)
    if (project / "project.yaml").exists():
        raise J2Error(f"{project} already is a project")
    for sub in ("original", "src", "res", "patched", "logs", "reports", "versions", "screenshots"):
        (project / sub).mkdir(parents=True, exist_ok=True)
    original = project / "original" / jar.name
    shutil.copy2(jar, original)
    original.chmod(0o444)
    jad = jar.with_suffix(".jad")
    if jad.exists():
        shutil.copy2(jad, project / "original" / jad.name)
    unpack(original, project / "unpacked")
    analysis = inspect_to(original, project / "reports")
    name = original.stem
    (project / "project.yaml").write_text(
        f"# j2me-master project. src/: replacement .java files. res/: replacement or new resources.\n"
        f"# patched/: replacement .class files. Everything else comes unchanged from base_jar.\n"
        f"name: {name!r}\nbase_jar: {'original/' + jar.name!r}\nencoding: UTF-8\ndelete: []\n", encoding="utf-8")
    write_json(project / "original" / "origin.json", {"source": str(jar), "sha256": sha256(original), "imported": now()})
    return analysis

def main(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master unpack")
    p.add_argument("jar")
    p.add_argument("-o", "--out", help="directory (default: <jar name>_unpacked)")
    args = p.parse_args(argv)
    out = unpack(args.jar, args.out or Path(args.jar).stem + "_unpacked")
    print(f"unpacked to {out} (sha256 of source: {sha256(args.jar)})")

def main_import(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master import")
    p.add_argument("jar")
    p.add_argument("project", nargs="?", help="default: projects/<jar name>")
    args = p.parse_args(argv)
    project = Path(args.project or Path("projects") / Path(args.jar).stem)
    a = import_jar(args.jar, project)
    print(f"project {project} created; original sha256 {a['sha256']}; analysis in {project / 'reports'}")

if __name__ == "__main__":
    main_guard(main)
