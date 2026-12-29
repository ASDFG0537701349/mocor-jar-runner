#!/usr/bin/env bash
# Isolated install: a Python venv and every tool under j2me-master/tools. No sudo, no global changes.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
command -v python3 >/dev/null || { echo "python3 is required (macOS: xcode-select --install)" >&2; exit 1; }
command -v git >/dev/null || { echo "git is required" >&2; exit 1; }
if [ ! -x "$ROOT/tools/venv/bin/python" ]; then
  python3 -m venv "$ROOT/tools/venv"
fi
"$ROOT/tools/venv/bin/python" -m pip install --quiet --disable-pip-version-check -r "$ROOT/config/requirements.txt"
"$ROOT/tools/venv/bin/python" "$ROOT/scripts/setup_tools.py" "$@"
