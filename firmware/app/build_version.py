# SPDX-License-Identifier: MIT
"""Generate the trainer's flash-resident build ID from firmware history."""

from pathlib import Path
import subprocess
import sys


def git(*args):
    return subprocess.check_output(
        ["git", "--no-optional-locks", *args], cwd=Path(__file__).resolve().parents[1], text=True,
        stderr=subprocess.DEVNULL,
    ).strip()


def build_version():
    try:
        if git("rev-parse", "--is-shallow-repository") == "true":
            raise ValueError("Incomplete history")
        head = git("rev-parse", "--verify", "HEAD")
        count = int(git("rev-list", "--count", head, "--", "."))
        if not count:
            raise ValueError("No firmware history")
        dirty = git("diff", "--name-only", head, "--", ".")
    except (OSError, subprocess.CalledProcessError, ValueError):
        print("Warning: full Git history unavailable, firmware build ID unknown", file=sys.stderr)
        return "unknown", "unknown"
    revision = head[:8]
    build_id, summary = f"{count}-g{revision}", f"{count} ({revision})"
    if dirty:
        return build_id + "-dirty", summary + " -dirty"
    return build_id, summary


if __name__ == "__main__":
    header = Path(sys.argv[1])
    build_id, summary = build_version()
    content = f'#define WORKOUT_BUILD_ID {build_id}\n#define WORKOUT_BUILD_SUMMARY "{summary}"\n'
    if not header.exists() or header.read_text() != content:
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_text(content, encoding="ascii")
