"""Link this folder as the `j2me-master` skill for the agents that read SKILL.md.

One shared engine; each "adapter" is only a symlink in the location the agent scans:
  Claude Code       ~/.claude/skills/
  Codex, Gemini CLI ~/.agents/skills/   (both read it, so one link serves both)
"""
import argparse, sys
from pathlib import Path
from common import ROOT, J2Error, main_guard

TARGETS = {"claude": Path(".claude/skills"), "agents": Path(".agents/skills")}

def main(argv=None):
    p = argparse.ArgumentParser()
    p.add_argument("--target", choices=TARGETS, action="append", help="default: both")
    p.add_argument("--uninstall", action="store_true")
    args = p.parse_args(argv)
    for key in args.target or TARGETS:
        link = Path.home() / TARGETS[key] / "j2me-master"
        ours = link.is_symlink() and link.resolve() == ROOT
        if link.exists() and not ours or link.is_symlink() and not ours:
            raise J2Error(f"{link} exists and is not a link to {ROOT}; leaving it alone")
        if args.uninstall:
            if ours:
                link.unlink()
            print(f"removed {link}")
        else:
            link.parent.mkdir(parents=True, exist_ok=True)
            if not ours:
                link.symlink_to(ROOT, target_is_directory=True)
            print(f"{link} -> {ROOT}")

if __name__ == "__main__":
    main_guard(main)
