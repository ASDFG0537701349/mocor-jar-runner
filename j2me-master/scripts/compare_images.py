"""Visual regression: changed pixels, SSIM, changed regions, diff map, overlay, side by side."""
import argparse, json, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from common import J2Error, main_guard, defaults, write_json

def _box_mean(a, k):
    s = np.cumsum(np.cumsum(np.pad(a, ((1, 0), (1, 0))), axis=0), axis=1)
    return (s[k:, k:] - s[:-k, k:] - s[k:, :-k] + s[:-k, :-k]) / (k * k)

def ssim(a, b, k=8):
    """Mean structural similarity of two grey arrays, uniform k x k window."""
    k = min(k, *a.shape)
    a, b = a.astype(np.float64), b.astype(np.float64)
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2
    ma, mb = _box_mean(a, k), _box_mean(b, k)
    va, vb = _box_mean(a * a, k) - ma * ma, _box_mean(b * b, k) - mb * mb
    cov = _box_mean(a * b, k) - ma * mb
    return float(np.mean(((2 * ma * mb + c1) * (2 * cov + c2)) / ((ma * ma + mb * mb + c1) * (va + vb + c2))))

def regions(mask, cell=8):
    """Bounding boxes [x, y, w, h] of connected groups of changed cells."""
    h, w = mask.shape
    todo = {(int(y) // cell, int(x) // cell) for y, x in zip(*np.nonzero(mask))}
    boxes = []
    while todo:
        stack = [todo.pop()]
        group = [stack[0]]
        while stack:
            cy, cx = stack.pop()
            for n in [(cy + dy, cx + dx) for dy in (-1, 0, 1) for dx in (-1, 0, 1)]:
                if n in todo:
                    todo.remove(n)
                    stack.append(n)
                    group.append(n)
        ys, xs = [g[0] for g in group], [g[1] for g in group]
        x0, y0 = min(xs) * cell, min(ys) * cell
        boxes.append([x0, y0, min(w, (max(xs) + 1) * cell) - x0, min(h, (max(ys) + 1) * cell) - y0])
    return sorted(boxes, key=lambda b: (b[1], b[0]))

def compare(before, after, out_prefix=None, ignore=(), cfg=None):
    cfg = cfg or defaults()["visual"]
    try:
        a_img, b_img = Image.open(before).convert("RGB"), Image.open(after).convert("RGB")
    except (OSError, ValueError) as e:
        raise J2Error(f"cannot read image: {e}")
    if a_img.size != b_img.size:
        return {"status": "FAIL", "reason": f"size differs: {a_img.size} vs {b_img.size}", "changed_percent": 100.0,
                "ssim": 0.0, "regions": []}
    a, b = np.asarray(a_img).astype(np.int16), np.asarray(b_img).astype(np.int16)
    for x, y, w, h in ignore:
        b = b.copy()
        b[y:y + h, x:x + w] = a[y:y + h, x:x + w]
    mask = (np.abs(a - b) > cfg["pixel_tolerance"]).any(axis=2)
    percent = float(mask.mean() * 100)
    grey = lambda v: v @ np.array([0.299, 0.587, 0.114])
    score = ssim(grey(a), grey(b))
    status = ("FAIL" if percent > cfg["fail_percent"] or score < cfg["min_ssim"]
              else "WARNING" if percent > cfg["warn_percent"] else "PASS")
    result = {"status": status, "changed_percent": round(percent, 3), "ssim": round(score, 4),
              "regions": regions(mask), "ignored": [list(r) for r in ignore]}
    if out_prefix:
        out_prefix = Path(out_prefix)
        out_prefix.parent.mkdir(parents=True, exist_ok=True)
        diff = (np.asarray(b_img) // 4).astype(np.uint8)
        diff[mask] = (255, 0, 255)
        overlay = Image.blend(a_img, b_img, 0.5)
        draw = ImageDraw.Draw(overlay)
        for x, y, w, h in result["regions"]:
            draw.rectangle([x, y, x + w - 1, y + h - 1], outline=(255, 0, 0))
        side = Image.new("RGB", (a_img.width * 3 + 16, a_img.height), (128, 128, 128))
        for i, im in enumerate((a_img, b_img, Image.fromarray(diff))):
            side.paste(im, (i * (a_img.width + 8), 0))
        for name, im in (("diff", Image.fromarray(diff)), ("overlay", overlay), ("side", side)):
            path = out_prefix.with_name(f"{out_prefix.name}_{name}.png")
            im.save(path)
            result[name] = str(path)
    return result

def main(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master compare")
    p.add_argument("before")
    p.add_argument("after")
    p.add_argument("-o", "--out", default="screenshots/diff/compare")
    p.add_argument("--ignore", action="append", default=[], metavar="X,Y,W,H", help="dynamic region")
    p.add_argument("--json", action="store_true")
    args = p.parse_args(argv)
    try:
        ignore = [tuple(int(v) for v in r.split(",")) for r in args.ignore]
        assert all(len(r) == 4 for r in ignore)
    except (ValueError, AssertionError):
        raise J2Error("--ignore expects X,Y,W,H")
    r = compare(args.before, args.after, args.out, ignore)
    write_json(args.out + ".json", r)
    print(json.dumps(r, indent=2) if args.json else
          f"{r['status']}: {r['changed_percent']}% pixels changed, SSIM {r['ssim']}, regions {r['regions']}")
    return 1 if r["status"] == "FAIL" else 0

if __name__ == "__main__":
    main_guard(main)
