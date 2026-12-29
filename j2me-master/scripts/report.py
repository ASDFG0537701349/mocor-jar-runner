"""Markdown + HTML report from the project's latest build and test results. Never invents a PASS."""
import argparse, html, os, sys
from pathlib import Path
from common import J2Error, main_guard, read_json, sha256, now
from build import load_project, output_jar

def collect(project):
    project, conf = load_project(project)
    reports = project / "reports"
    build = read_json(reports / "build.json")
    jar = output_jar(project, conf)
    digest = sha256(jar) if jar.exists() else None
    tests = [read_json(f) for f in sorted(reports.glob("test_*.json"))]
    fresh = [t for t in tests if t["jar_sha256"] == digest]
    analysis = read_json(reports / "jar_analysis.json") or {}
    stage = lambda n: (build or {}).get("stages", {}).get(n, {}).get("status", "NOT RUN")
    worst = lambda v: next((s for s in ("FAIL", "WARNING", "PASS") if s in v), "NOT RUN")
    status = {
        "Build": "NOT RUN" if not build else "PASS" if build.get("ok") else "FAIL",
        "Compilation": stage("compilation"), "Preverification": stage("preverification"),
        "Packaging": stage("packaging"),
        "Emulator Launch": "NOT RUN" if not fresh else "PASS" if all(t["launched"] for t in fresh) else "FAIL",
        "Navigation": worst([t["navigation"] for t in fresh]),
        "Visual Regression": worst([t["visual"] for t in fresh]),
        "Device Compatibility": "NOT VERIFIED",
    }
    return project, conf, build, fresh, len(tests) - len(fresh), analysis, status, digest

def markdown(project, out_dir):
    project, conf, build, tests, stale, a, status, digest = collect(project)
    rel = lambda p: os.path.relpath(p, out_dir).replace(os.sep, "/")
    m = a.get("manifest", {})
    L = [f"# Report: {conf['name']}", "", f"Generated {now()}", "", "## Application", "",
         f"- Name: {m.get('MIDlet-Name', 'Unknown')}", f"- Version: {m.get('MIDlet-Version', 'Unknown')}",
         f"- Original SHA-256: `{a.get('sha256', 'n/a (project has no original)')}`",
         f"- Built SHA-256: `{digest or 'not built'}`", "", "## Results", "", "| Area | Status |", "|---|---|"]
    L += [f"| {k} | {v} |" for k, v in status.items()]
    if stale:
        L += ["", f"{stale} test result file(s) were produced for a different build and are excluded."]
    if build:
        L += ["", "## Changes", ""] + ([f"- {k}: {', '.join(v)}" for k, v in build["changes"].items() if v] or ["- none"])
        L += ["", "## Build stages", ""] + [f"- {k}: {v['status']} {v['detail'][:500]}" for k, v in build["stages"].items()]
        L += ["", "## Warnings", ""] + ([f"- {w}" for w in build["warnings"]] or ["- none"])
        if build.get("error"):
            L += ["", "## Build error", "", "```", build["error"], "```"]
    for t in tests:
        L += ["", f"## Scenario: {t['scenario']} - {t['status']}", "",
              f"Run `{t['run_id']}`, resolution {t['resolution']}"
              f"{' (assumed: the JAR declares none)' if t['resolution_assumed'] else ''}, keys: {' '.join(t['keys']) or 'none'}", ""]
        L += [f"- {c['status']} {c['check']} {c['detail']}" for c in t["checks"]]
        L += ["", "### Screenshots", ""]
        L += [f"**{s['name']}**\n\n![{s['name']}]({rel(s['file'])})\n" for s in t["screenshots"]]
        for label, c in t["comparisons"].items():
            L += [f"### Comparison {label}: {c['status']}", "",
                  f"{c['changed_percent']}% changed, SSIM {c['ssim']}, regions {c['regions']}", ""]
            if c.get("side"):
                L += [f"![before / after / diff]({rel(c['side'])})", "", f"[overlay]({rel(c['overlay'])})", ""]
    L += ["", "## Not verified", "",
          "- Behaviour on a physical device (memory limits, key codes, fonts, BiDi, timing, vendor APIs).",
          "- Preverification output was not checked by a real CLDC VM.",
          "- Audio output (the harness runs headless).", ""]
    if not tests:
        L += ["- No emulator test was run against the current build.", ""]
    return "\n".join(L), status

def to_html(md, title):
    """Just enough Markdown for this report."""
    import re
    inline = lambda s: re.sub(r"`([^`]*)`", r"<code>\1</code>",
                              re.sub(r"(?<!!)\[([^\]]+)\]\(([^)]+)\)", r'<a href="\2">\1</a>',
                                     re.sub(r"!\[([^\]]*)\]\(([^)]+)\)", r'<img alt="\1" src="\2">',
                                            re.sub(r"\*\*([^*]+)\*\*", r"<b>\1</b>", html.escape(s)))))
    out, table, code = [], False, False
    for line in md.split("\n"):
        if line.startswith("```"):
            out.append("</pre>" if code else "<pre>")
            code = not code
            continue
        if code:
            out.append(html.escape(line))
            continue
        if line.startswith("|"):
            if set(line) <= set("|-"):
                continue
            cells = [c.strip() for c in line.strip("|").split("|")]
            out.append(("" if table else "<table>") + "<tr>" + "".join(
                f'<td class="{c.split()[0] if c else ""}">{inline(c)}</td>' for c in cells) + "</tr>")
            table = True
            continue
        if table:
            out.append("</table>")
            table = False
        m = re.match(r"(#+) (.*)", line)
        if m:
            out.append(f"<h{len(m[1])}>{inline(m[2])}</h{len(m[1])}>")
        elif line.startswith("- "):
            out.append(f"<div>• {inline(line[2:])}</div>")
        elif line:
            out.append(f"<p>{inline(line)}</p>")
    return ('<!doctype html><meta charset="utf-8"><title>' + html.escape(title) + "</title><style>"
            "body{font-family:sans-serif;max-width:900px;margin:auto;padding:16px}td{border:1px solid #999;padding:4px 10px}"
            "img{image-rendering:pixelated;max-width:100%;border:1px solid #888}.PASS{color:#070}.FAIL{color:#b00}"
            ".WARNING{color:#a60}pre{white-space:pre-wrap}</style>" + "\n".join(out) + "\n")

def make_report(project):
    out_dir = Path(project).resolve() / "reports"
    md, status = markdown(project, out_dir)
    (out_dir / "report.md").write_text(md, encoding="utf-8")
    (out_dir / "report.html").write_text(to_html(md, "j2me-master report"), encoding="utf-8")
    return status, out_dir

def main(argv=None):
    p = argparse.ArgumentParser(prog="j2me-master report")
    p.add_argument("project")
    args = p.parse_args(argv)
    status, out = make_report(args.project)
    for k, v in status.items():
        print(f"{k}: {v}")
    print(f"reports: {out / 'report.md'} , {out / 'report.html'}")

if __name__ == "__main__":
    main_guard(main)
