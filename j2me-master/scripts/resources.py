"""Resource catalogue and safe edits inside a project (never touches unpacked/ or original/)."""
import argparse, io, json, shutil, sys
from pathlib import Path
from PIL import Image, ImageDraw
from classfile import ClassFile, replace_string
from common import J2Error, main_guard, open_jar, write_json
from build import load_project
from inspect_jar import analyze

def base_entries(project):
    project, conf = load_project(project)
    if not conf.get("base_jar"):
        raise J2Error("this project has no base JAR")
    with open_jar(project / conf["base_jar"]) as z:
        return project, {i.filename: z.read(i) for i in z.infolist() if not i.is_dir()}

def safe_member(root, name):
    dest = (root / name.lstrip("/")).resolve()
    if root.resolve() not in dest.parents:
        raise J2Error(f"path escapes the project: {name}")
    return dest

def catalog(jar, out):
    """Extract every non-class resource, a contact sheet of the images and an index."""
    out = Path(out)
    a = analyze(jar)
    with open_jar(jar) as z:
        items = [f for f in a["files"] if f["type"] != "class"]
        for f in items:
            dest = safe_member(out / "files", f["path"]) if (out / "files").mkdir(parents=True, exist_ok=True) is None else None
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(z.read(f["path"]))
        images = [f for f in items if "width" in f]
        if images:
            cols, cell = 6, 128
            sheet = Image.new("RGB", (cols * cell, ((len(images) + cols - 1) // cols) * (cell + 24)), (90, 90, 90))
            draw = ImageDraw.Draw(sheet)
            for i, f in enumerate(images):
                x, y = (i % cols) * cell, (i // cols) * (cell + 24)
                with Image.open(io.BytesIO(z.read(f["path"]))) as im:
                    im = im.convert("RGBA")
                    scale = min(4, max(1, cell // max(im.size)))
                    im = im.resize((im.width * scale, im.height * scale), Image.NEAREST)
                    im.thumbnail((cell, cell))
                    sheet.paste(im, (x, y), im)
                draw.text((x + 2, y + cell + 2), f"{f['path'][-20:]}", fill=(255, 255, 255))
                draw.text((x + 2, y + cell + 12), f"{f['width']}x{f['height']}", fill=(255, 255, 0))
            sheet.save(out / "contact_sheet.png")
    write_json(out / "resources.json", {"resources": items, "duplicates": a["duplicate_resources"],
                                        "no_literal_reference": a["resources_without_literal_reference"]})
    return items

def replace(project, member, new_file, allow_resize=False):
    project, entries = base_entries(project)
    if member not in entries:
        raise J2Error(f"{member} is not in the base JAR (to add a new file, put it under res/)")
    new = Path(new_file).read_bytes()
    try:
        with Image.open(io.BytesIO(entries[member])) as old:
            old_info = (old.format, old.size)
    except OSError:
        old_info = None
    if old_info:
        try:
            with Image.open(io.BytesIO(new)) as im:
                if im.format != old_info[0]:
                    raise J2Error(f"format differs: {old_info[0]} expected, {im.format} given")
                if im.size != old_info[1] and not allow_resize:
                    raise J2Error(f"size differs: {old_info[1]} expected, {im.size} given (--allow-resize to force)")
                if im.format == "PNG" and (im.info.get("interlace") or im.mode.startswith(("I", "F"))):
                    raise J2Error("interlaced or 16-bit PNG is not safe on J2ME")
        except OSError:
            raise J2Error(f"{new_file} is not a readable image")
    dest = safe_member(project / "res", member)
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(new)
    return dest

def strings(project):
    project, entries = base_entries(project)
    return {n: [s for _, s in ClassFile(d).strings()] for n, d in sorted(entries.items()) if n.endswith(".class")}

def set_string(project, old, new, only=None):
    """Patch String literals in the constant pool; no recompilation, offsets unchanged."""
    project, entries = base_entries(project)
    if only and only not in entries:
        raise J2Error(f"{only} is not in the base JAR")
    changed = {}
    for name, data in sorted(entries.items()):
        if not name.endswith(".class") or (only and name != only):
            continue
        current = safe_member(project / "patched", name)
        out, n = replace_string(current.read_bytes() if current.exists() else data, old, new)
        if n:
            current.parent.mkdir(parents=True, exist_ok=True)
            current.write_bytes(out)
            changed[name] = n
    if not changed:
        raise J2Error(f"no String literal equals {old!r}")
    return changed

def main(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master resources")
    sub = p.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("catalog"); c.add_argument("jar"); c.add_argument("-o", "--out", default="reports/resources")
    r = sub.add_parser("replace"); r.add_argument("project"); r.add_argument("member"); r.add_argument("file")
    r.add_argument("--allow-resize", action="store_true")
    s = sub.add_parser("strings"); s.add_argument("project")
    t = sub.add_parser("set-string"); t.add_argument("project"); t.add_argument("old"); t.add_argument("new")
    t.add_argument("--class", dest="only", help="only this entry, e.g. a.class")
    args = p.parse_args(argv)
    if args.cmd == "catalog":
        print(f"{len(catalog(args.jar, args.out))} resources extracted to {args.out}")
    elif args.cmd == "replace":
        print(f"override written: {replace(args.project, args.member, args.file, args.allow_resize)}")
    elif args.cmd == "strings":
        print(json.dumps(strings(args.project), ensure_ascii=False, indent=2))
    else:
        print(f"patched: {set_string(args.project, args.old, args.new, args.only)}; rebuild to apply")

if __name__ == "__main__":
    main_guard(main)
