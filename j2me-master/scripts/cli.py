"""j2me-master: single entry point."""
import importlib, json, shutil, sys
from pathlib import Path
from common import ROOT, J2Error, main_guard, sha256

COMMANDS = {
    "doctor": ("doctor", "main", "check the installed tools"),
    "inspect": ("inspect_jar", "main", "analyse a JAR (JAR_ANALYSIS.md + json)"),
    "unpack": ("unpack_jar", "main", "safe extraction"),
    "import": ("unpack_jar", "main_import", "create an isolated project from a JAR"),
    "new": (None, None, "create a new MIDlet project from the template"),
    "decompile": ("decompile", "main", "decompile with 4 engines and compare"),
    "resources": ("resources", "main", "catalog | replace | strings | set-string"),
    "build": ("build", "main", "compile, preverify, package a project"),
    "preverify": ("preverify", "main", "preverify a class directory"),
    "package": ("package", "main", "pack a directory into JAR + JAD"),
    "run": ("run_emulator", "main", "drive the emulator with a command script"),
    "screenshot": ("capture", "main", "launch a JAR and capture the screen"),
    "ocr": ("capture", "main_ocr", "local OCR of a screenshot"),
    "test": ("test_ui", "main", "run UI scenarios with visual regression"),
    "compare": ("compare_images", "main", "compare two images"),
    "report": ("report", "main", "Markdown + HTML report"),
    "versions": (None, None, "list saved builds of a project"),
    "restore": (None, None, "restore a saved build of a project"),
}

def new_project(argv):
    if len(argv) != 1:
        raise J2Error("usage: j2me-master new <directory>")
    dest = Path(argv[0])
    if dest.exists():
        raise J2Error(f"{dest} already exists")
    shutil.copytree(ROOT / "templates" / "midlet", dest)
    print(f"created {dest}")

def versions(argv, restore=False):
    from build import load_project, output_jar, keep_previous
    if len(argv) != (2 if restore else 1):
        raise J2Error("usage: j2me-master " + ("restore <project> <version file>" if restore else "versions <project>"))
    from versions_helper import list_versions
    project, conf = load_project(argv[0])
    if not restore:
        for f in list_versions(project):
            print(f"{f.name}  sha256={sha256(f)}")
        return
    source = project / "versions" / Path(argv[1]).name
    if not source.is_file():
        raise J2Error(f"no such version: {source.name}")
    jar = output_jar(project, conf)
    keep_previous(project, jar)
    jar.parent.mkdir(exist_ok=True)
    shutil.copy2(source, jar)
    print(f"{jar} restored from {source.name} (sources in src/ are unchanged)")

def main():
    argv = sys.argv[1:]
    if not argv or argv[0] in ("-h", "--help", "help") or argv[0] not in COMMANDS:
        print("usage: j2me-master <command> [args]   (each command accepts --help)\n")
        for name, (_, _, text) in COMMANDS.items():
            print(f"  {name:11s} {text}")
        return 0 if not argv or argv[0] in ("-h", "--help", "help") else 2
    cmd, rest = argv[0], argv[1:]
    if cmd == "new":
        return new_project(rest)
    if cmd in ("versions", "restore"):
        return versions(rest, cmd == "restore")
    module, func, _ = COMMANDS[cmd]
    return getattr(importlib.import_module(module), func)(rest)

if __name__ == "__main__":
    main_guard(main)
