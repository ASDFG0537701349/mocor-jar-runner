"""Static analysis of a JAR: files, manifest, classes, APIs, resources -> JSON + Markdown."""
import argparse, collections, hashlib, io, json, re, sys
from pathlib import Path
from classfile import ClassFile
from common import J2Error, main_guard, open_jar, parse_manifest, sha256, write_json, now

TYPES = {".class": "class", ".png": "PNG image", ".gif": "GIF image", ".jpg": "JPEG image", ".jpeg": "JPEG image",
         ".bmp": "BMP image", ".wav": "WAV audio", ".mid": "MIDI audio", ".midi": "MIDI audio", ".mp3": "MP3 audio",
         ".amr": "AMR audio", ".txt": "text", ".xml": "XML", ".properties": "properties", ".mf": "manifest",
         ".ttf": "font", ".otf": "font", ".sf": "signature", ".rsa": "signature", ".dsa": "signature"}
MAGIC = ((b"\x89PNG", "PNG image"), (b"GIF8", "GIF image"), (b"\xff\xd8\xff", "JPEG image"), (b"MThd", "MIDI audio"),
         (b"RIFF", "WAV audio"), (b"ID3", "MP3 audio"), (b"\xca\xfe\xba\xbe", "class"), (b"BM", "BMP image"))
PLATFORM = ("java/", "javax/microedition/")
OPTIONAL_APIS = {"javax/bluetooth/": "JSR-82 Bluetooth", "javax/wireless/messaging/": "JSR-120/205 Messaging",
                 "javax/microedition/m3g/": "JSR-184 M3G", "javax/microedition/location/": "JSR-179 Location",
                 "javax/microedition/io/file/": "JSR-75 FileConnection", "javax/microedition/pim/": "JSR-75 PIM",
                 "javax/microedition/m2g/": "JSR-226 SVG", "javax/microedition/khronos/": "JSR-239 OpenGL ES"}
VENDORS = {"com/nokia/": "Nokia", "com/siemens/": "Siemens", "com/motorola/": "Motorola", "com/samsung/": "Samsung",
           "com/sonyericsson/": "Sony Ericsson", "com/sprintpcs/": "Sprint", "com/vodafone/": "Vodafone",
           "com/mascotcapsule/": "Mascot Capsule 3D", "com/sun/midp/": "Sun private", "com/nttdocomo/": "DoJa",
           "com/kddi/": "KDDI", "mmpp/": "LG/MMPP", "com/lg/": "LG", "com/xce/": "SKT XCE"}
RESOLUTION_KEYS = ("Nokia-MIDlet-Original-Display-Size", "MIDlet-Original-Display-Size",
                   "Nokia-MIDlet-Target-Display-Size", "SEMC-Screen-Size", "MIDxlet-ScreenSize")

def file_type(name, data):
    for magic, kind in MAGIC:
        if data.startswith(magic):
            return kind
    return TYPES.get(Path(name).suffix.lower(), "binary data")

def image_info(data):
    try:
        from PIL import Image
        with Image.open(io.BytesIO(data)) as im:
            return {"width": im.width, "height": im.height, "mode": im.mode}
    except Exception:
        return None

def declared_resolution(manifest, names):
    for key in RESOLUTION_KEYS:
        m = re.match(r"\s*(\d{2,4})\s*[,x*]\s*(\d{2,4})", manifest.get(key, ""))
        if m:
            return [int(m[1]), int(m[2])], f"manifest {key}"
    for text in names:
        m = re.search(r"(?<!\d)(128|132|176|208|240|320|352|360)[x_](128|160|176|208|220|320|400|416|640)(?!\d)", text)
        if m:
            return [int(m[1]), int(m[2])], f"file name '{text}' (heuristic)"
    return None, None

def manifest_checks(manifest, entries, classes):
    out = []
    add = lambda level, msg: out.append({"level": level, "message": msg})
    if not manifest:
        add("ERROR", "META-INF/MANIFEST.MF is missing or empty")
        return out
    for key in ("MIDlet-Name", "MIDlet-Version", "MIDlet-Vendor", "MicroEdition-Configuration", "MicroEdition-Profile"):
        if key not in manifest:
            add("WARNING", f"required attribute {key} is missing")
    midlets = [(k, v) for k, v in manifest.items() if re.fullmatch(r"MIDlet-\d+", k)]
    if not midlets:
        add("ERROR", "no MIDlet-<n> entry")
    for key, value in midlets:
        parts = [p.strip() for p in value.split(",")]
        if len(parts) < 3:
            add("ERROR", f"{key} must be 'name, icon, class'")
            continue
        cls = parts[2].replace(".", "/")
        if cls not in classes:
            add("ERROR", f"{key}: entry class {parts[2]} is not in the JAR")
        if parts[1] and parts[1].lstrip("/") not in entries:
            add("WARNING", f"{key}: icon {parts[1]} is not in the JAR")
    icon = manifest.get("MIDlet-Icon", "")
    if icon and icon.lstrip("/") not in entries:
        add("WARNING", f"MIDlet-Icon {icon} is not in the JAR")
    return out

def analyze(jar_path):
    jar_path = Path(jar_path)
    with open_jar(jar_path) as z:
        bad = z.testzip()
        if bad:
            raise J2Error(f"corrupt entry: {bad}")
        blobs = {i.filename: z.read(i) for i in z.infolist() if not i.is_dir()}
    manifest = parse_manifest(blobs.get("META-INF/MANIFEST.MF", b""))
    classes, class_errors = {}, []
    for name, data in blobs.items():
        if name.endswith(".class"):
            try:
                cf = ClassFile(data)
                classes[cf.name] = cf
                if name[:-6] != cf.name:
                    class_errors.append(f"{name}: declares class {cf.name} (path mismatch)")
            except Exception as e:
                class_errors.append(f"{name}: cannot parse ({e})")

    literals = collections.defaultdict(set)
    for cname, cf in classes.items():
        for _, s in cf.strings():
            literals[s.lstrip("/")].add(cname)
    manifest_values = {p.strip().lstrip("/") for v in manifest.values() for p in v.split(",")}
    files, image_bytes, by_hash = [], 0, collections.defaultdict(list)
    for name, data in sorted(blobs.items()):
        kind, digest = file_type(name, data), hashlib.sha256(data).hexdigest()
        entry = {"path": name, "type": kind, "size": len(data), "sha256": digest}
        if "image" in kind:
            info = image_info(data)
            if info:
                entry.update(info)
                image_bytes += info["width"] * info["height"] * 4
            else:
                entry["error"] = "image cannot be decoded"
        if kind != "class" and not name.startswith("META-INF/"):
            base = name.rsplit("/", 1)[-1]
            used = literals.get(name, set()) | literals.get(base, set())
            entry["referenced_by"] = sorted(used) + (["MANIFEST"] if name in manifest_values else [])
            by_hash[digest].append(name)
        files.append(entry)

    references = set()
    for cf in classes.values():
        references |= cf.referenced_classes()
        for m in cf.methods:
            references |= {c for c, _, _ in m["calls"] if not c.startswith("[")}
    external = sorted(references - set(classes))
    calls_by = {c for cf in classes.values() for m in cf.methods for c in m["calls"]}
    uses = lambda cls, meth=None: any(c == cls and (meth is None or n == meth) for c, n, _ in calls_by)

    def ancestors(name):
        while name in classes:
            name = classes[name].super
            yield name

    midlets = [c for c in classes if "javax/microedition/midlet/MIDlet" in ancestors(c)]
    canvases = [c for c in classes if "javax/microedition/lcdui/Canvas" in ancestors(c)]
    game_canvases = [c for c in classes if "javax/microedition/lcdui/game/GameCanvas" in ancestors(c)]
    key_codes, keyed = collections.defaultdict(set), []
    for cname, cf in classes.items():
        for m in cf.methods:
            if m["name"] in ("keyPressed", "keyReleased", "keyRepeated", "commandAction"):
                keyed.append(f"{cname}.{m['name']}")
                if m["desc"] == "(I)V":
                    key_codes[cname] |= set(m["ints"])

    lcdui_widgets = sorted({c.rsplit("/", 1)[1] for c in references
                            if c.startswith("javax/microedition/lcdui/") and c.count("/") == 3}
                           & {"Form", "List", "Alert", "TextBox", "TextField", "ChoiceGroup", "Gauge",
                              "StringItem", "ImageItem", "DateField", "Command", "Ticker"})
    features = {
        "Canvas": bool(canvases), "GameCanvas": bool(game_canvases), "LCDUI_widgets": lcdui_widgets,
        "RMS": uses("javax/microedition/rms/RecordStore"), "Timer": "java/util/Timer" in references,
        "Thread": "java/lang/Thread" in references, "key_handlers": sorted(set(keyed)),
        "drawing": sorted({n for c, n, _ in calls_by if c == "javax/microedition/lcdui/Graphics" and n.startswith("draw")}),
        "resource_loading": uses("java/lang/Class", "getResourceAsStream") or uses("javax/microedition/lcdui/Image", "createImage"),
        "sound": any(c.startswith("javax/microedition/media/") for c in references),
        "network": uses("javax/microedition/io/Connector"),
        "colors_set_in_code": uses("javax/microedition/lcdui/Graphics", "setColor"),
    }
    optional = sorted({label for c in references for prefix, label in OPTIONAL_APIS.items() if c.startswith(prefix)})
    vendors = sorted({label for c in external for prefix, label in VENDORS.items() if c.startswith(prefix)})
    resolution, source = declared_resolution(manifest, [jar_path.name] + list(blobs))
    versions = collections.Counter(cf.major for cf in classes.values())
    signed = any(re.match(r"META-INF/.+\.(SF|RSA|DSA)$", n, re.I) for n in blobs) or any(
        k.startswith("MIDlet-Jar-RSA") for k in manifest)
    return {
        "generated": now(), "jar": jar_path.name, "size": jar_path.stat().st_size, "sha256": sha256(jar_path),
        "signed": signed, "manifest": manifest, "manifest_checks": manifest_checks(manifest, set(blobs), set(classes)),
        "profile": manifest.get("MicroEdition-Profile", "Unknown"),
        "configuration": manifest.get("MicroEdition-Configuration", "Unknown"),
        "class_versions": {str(k): v for k, v in sorted(versions.items())},
        "preverified_classes": sum(any(m["stackmap"] for m in cf.methods) for cf in classes.values()),
        "expected_resolution": resolution or "Unknown", "resolution_source": source or "Unknown",
        "estimated_decoded_image_bytes": image_bytes,
        "entry_classes": midlets, "canvas_classes": canvases, "features": features,
        "key_constants_in_handlers": {c: sorted(v) for c, v in key_codes.items()},
        "optional_apis": optional, "vendor_apis": vendors,
        "external_classes": external,
        "non_platform_classes": [c for c in external if not c.startswith(PLATFORM)],
        "duplicate_resources": [v for v in by_hash.values() if len(v) > 1],
        "resources_without_literal_reference": [f["path"] for f in files if f.get("referenced_by") == []],
        "class_errors": class_errors,
        "classes": [{"name": n, "super": cf.super, "interfaces": cf.interfaces, "major": cf.major,
                     "fields": [f"{f['name']} {f['desc']}" for f in cf.fields],
                     "methods": [{"name": m["name"], "desc": m["desc"],
                                  "calls": sorted({f"{c}.{n}{d}" for c, n, d in m["calls"]})} for m in cf.methods],
                     "depends_on": sorted((cf.referenced_classes() & set(classes)) - {n})}
                    for n, cf in sorted(classes.items())],
        "files": files,
    }

def markdown(a):
    L = [f"# JAR analysis: {a['jar']}", "", f"- SHA-256: `{a['sha256']}`", f"- Size: {a['size']} bytes",
         f"- Generated: {a['generated']}", f"- Signed: {'yes (any edit invalidates it)' if a['signed'] else 'no'}",
         f"- Profile / configuration: {a['profile']} / {a['configuration']}",
         f"- Class major versions: {a['class_versions']}; classes with stack maps: {a['preverified_classes']}",
         f"- Expected resolution: {a['expected_resolution']} (source: {a['resolution_source']})",
         f"- Decoded image memory if all loaded at once (estimate): {a['estimated_decoded_image_bytes']} bytes",
         "", "## Manifest", ""]
    L += [f"- `{k}`: {v}" for k, v in a["manifest"].items()] or ["- none"]
    L += ["", "## Manifest checks", ""] + ([f"- **{c['level']}** {c['message']}" for c in a["manifest_checks"]] or ["- no problems found"])
    L += ["", "## Code", "", f"- MIDlet classes: {', '.join(a['entry_classes']) or 'Unknown'}",
          f"- Canvas classes: {', '.join(a['canvas_classes']) or 'none found'}"]
    L += [f"- {k}: {v}" for k, v in a["features"].items()]
    L += [f"- Key constants in handlers: {a['key_constants_in_handlers'] or 'none found'}",
          f"- Optional APIs: {', '.join(a['optional_apis']) or 'none'}",
          f"- Vendor APIs: {', '.join(a['vendor_apis']) or 'none'}",
          f"- Unresolved non-platform classes: {', '.join(a['non_platform_classes']) or 'none'}"]
    if a["class_errors"]:
        L += ["", "## Class errors", ""] + [f"- {e}" for e in a["class_errors"]]
    L += ["", "## Classes", "", "| Class | Extends | Methods | Fields | Internal dependencies |", "|---|---|---|---|---|"]
    L += [f"| {c['name']} | {c['super']} | {len(c['methods'])} | {len(c['fields'])} | {', '.join(c['depends_on'])} |" for c in a["classes"]]
    L += ["", "## Files", "", "| Path | Type | Size | Dimensions | Referenced by | SHA-256 |", "|---|---|---|---|---|---|"]
    for f in a["files"]:
        dim = f"{f['width']}x{f['height']}" if "width" in f else ""
        L.append(f"| {f['path']} | {f['type']} | {f['size']} | {dim} | {', '.join(f.get('referenced_by', []))} | `{f['sha256'][:16]}` |")
    L += ["", f"Duplicate resources: {a['duplicate_resources'] or 'none'}",
          f"Resources with no literal reference in any class (may still be loaded by a computed name): "
          f"{', '.join(a['resources_without_literal_reference']) or 'none'}", "",
          "Full method-level call lists are in `jar_analysis.json`."]
    return "\n".join(L) + "\n"

def inspect_to(jar, out_dir):
    a = analyze(jar)
    out = Path(out_dir)
    write_json(out / "jar_analysis.json", a)
    (out / "JAR_ANALYSIS.md").write_text(markdown(a), encoding="utf-8")
    return a

def main(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master inspect")
    p.add_argument("jar")
    p.add_argument("-o", "--out", help="output directory (default: reports/<jar name>)")
    p.add_argument("--json", action="store_true", help="print the full JSON to stdout")
    args = p.parse_args(argv)
    out = Path(args.out or Path("reports") / Path(args.jar).stem)
    a = inspect_to(args.jar, out)
    if args.json:
        print(json.dumps(a, ensure_ascii=False, indent=2))
    else:
        errors = sum(c["level"] == "ERROR" for c in a["manifest_checks"])
        print(f"{a['jar']}: {len(a['classes'])} classes, {len(a['files'])} files, {a['profile']} {a['configuration']}, "
              f"resolution {a['expected_resolution']}, manifest errors {errors}")
        print(f"reports: {out / 'JAR_ANALYSIS.md'} , {out / 'jar_analysis.json'}")

if __name__ == "__main__":
    main_guard(main)
