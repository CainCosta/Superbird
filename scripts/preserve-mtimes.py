#!/usr/bin/env python3
"""Keep build timestamps on upstream/ files that a re-apply rewrites with identical content.

apply.sh resets upstream/ to the pinned commit and re-runs `git am` on every patch. Git rewrites
each patched file, so ninja and CMake see fresh mtimes on headers like LibWeb/DOM/Document.h and
rebuild most of the browser, even when only one unrelated patch changed.

    preserve-mtimes.py save <upstream-dir> <state-file> <new-base-sha>
        Run before the reset. Records the mtimes of every file the reset/re-apply can touch
        (files that differ between the current HEAD and the new base), skipping files with
        uncommitted edits, since those really do change.

    preserve-mtimes.py restore <upstream-dir> <state-file>
        Run after the patches are applied. Puts the old mtime back on every recorded file whose
        content is the same at the new HEAD as at the old HEAD.

Both steps are best effort: any git error just skips the optimization (a normal full rebuild).
"""

import json
import os
import subprocess
import sys


def git(upstream, *args):
    return subprocess.run(
        ["git", "-C", upstream, *args], check=True, capture_output=True
    ).stdout


def changed_paths(upstream, a, b):
    out = git(upstream, "diff", "--no-renames", "--name-only", "-z", a, b)
    return {p.decode() for p in out.split(b"\0") if p}


def save(upstream, state_file, new_base):
    try:
        os.remove(state_file)
    except FileNotFoundError:
        pass
    try:
        old_head = git(upstream, "rev-parse", "--verify", "-q", "HEAD").decode().strip()
        git(upstream, "cat-file", "-e", f"{new_base}^{{commit}}")
        touched = changed_paths(upstream, old_head, new_base)
        dirty_out = git(upstream, "diff", "--no-renames", "--name-only", "-z", "HEAD")
        dirty = {p.decode() for p in dirty_out.split(b"\0") if p}
    except subprocess.CalledProcessError:
        return
    mtimes = {}
    for rel in sorted(touched - dirty):
        try:
            st = os.lstat(os.path.join(upstream, rel))
        except FileNotFoundError:
            continue
        mtimes[rel] = [st.st_atime_ns, st.st_mtime_ns]
    with open(state_file, "w", encoding="utf-8") as f:
        json.dump({"old_head": old_head, "mtimes": mtimes}, f)


def restore(upstream, state_file):
    try:
        with open(state_file, encoding="utf-8") as f:
            state = json.load(f)
    except (FileNotFoundError, ValueError):
        return
    finally:
        try:
            os.remove(state_file)
        except FileNotFoundError:
            pass
    try:
        new_head = git(upstream, "rev-parse", "HEAD").decode().strip()
        changed = changed_paths(upstream, state["old_head"], new_head)
    except subprocess.CalledProcessError:
        return
    kept = 0
    for rel, (atime, mtime) in state["mtimes"].items():
        if rel in changed:
            continue
        path = os.path.join(upstream, rel)
        if not os.path.lexists(path):
            continue
        try:
            os.utime(path, ns=(atime, mtime), follow_symlinks=False)
            kept += 1
        except (NotImplementedError, OSError):
            continue
    if kept:
        print(f"[superbird] Kept build timestamps on {kept} unchanged patched file(s).")


def main():
    if len(sys.argv) == 5 and sys.argv[1] == "save":
        save(sys.argv[2], sys.argv[3], sys.argv[4])
    elif len(sys.argv) == 4 and sys.argv[1] == "restore":
        restore(sys.argv[2], sys.argv[3])
    else:
        print(__doc__, file=sys.stderr)
        sys.exit(2)


if __name__ == "__main__":
    main()
