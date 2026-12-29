# j2me-master

A toolkit and agent skill for Java ME (MIDP / CLDC) JARs: analyse, decompile, edit, build, preverify,
run headlessly, screenshot, compare and report. Not tied to any handset, vendor, theme or resolution.

```bash
bash scripts/setup.sh                 # needs python3 and git; everything else goes into tools/
bin/j2me-master doctor
bin/j2me-master-selftest              # 8 end-to-end and unit tests
tools/venv/bin/python scripts/install_skill.py
```

| Command | Purpose |
|---|---|
| `inspect`, `unpack`, `import`, `new` | analysis and projects |
| `decompile` | Sporeflower, CFR, Vineflower, Procyon; per-class best pick |
| `resources catalog/replace/strings/set-string` | resources and string patches |
| `build`, `preverify`, `package`, `versions`, `restore` | output JAR + JAD |
| `run`, `screenshot`, `test`, `compare`, `ocr`, `report` | emulator and verification |

Supported: Linux aarch64 (tested), macOS Apple Silicon (URLs pinned, **not yet run**). Other platforms need
entries in `config/tools.yaml`. `tesseract` is optional (`brew install tesseract tesseract-lang`).
Layout: `scripts/` engine, `harness/` Java emulator driver, `config/`, `templates/`, `fixtures/` test apps,
`tests/`, `docs/`. Projects and their screenshots, logs and reports live wherever you `import` them.

Licences: third-party tools are downloaded, not redistributed. `harness/J2MRunner.java` links FreeJ2ME-Plus
and is GPL-3.0-or-later.
