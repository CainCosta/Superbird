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
import time


def git(upstream, *args):
    return subprocess.run(
        ["git", "-C", upstream, *args], check=True, capture_output=True
    ).stdout


def git_input(upstream, stdin, *args):
    return subprocess.run(
        ["git", "-C", upstream, *args], input=stdin.encode(), check=True, capture_output=True
    ).stdout


def changed_paths(upstream, a, b):
    out = git(upstream, "diff", "--no-renames", "--name-only", "-z", a, b)
    return {p.decode() for p in out.split(b"\0") if p}


def save(upstream, state_file, new_base):
    # Drop state left behind by applies that failed before their restore step.
    state_dir = os.path.dirname(state_file) or "."
    for name in os.listdir(state_dir):
        if name.startswith("superbird-mtimes.") and name.endswith(".json"):
            path = os.path.join(state_dir, name)
            try:
                if path == state_file or os.path.getmtime(path) < time.time() - 3600:
                    os.remove(path)
            except OSError:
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
    candidates = [
        rel
        for rel in state["mtimes"]
        if rel not in changed and os.path.isfile(os.path.join(upstream, rel))
        and not os.path.islink(os.path.join(upstream, rel))
    ]
    if not candidates:
        return
    # Only trust files whose bytes on disk are exactly what git has at HEAD (no assume-unchanged,
    # smudge or line-ending surprises), so a kept timestamp never hides a real change.
    try:
        tree = git(upstream, "ls-tree", "-r", "-z", "HEAD")
        on_disk = git_input(upstream, "\n".join(candidates) + "\n", "hash-object", "--no-filters", "--stdin-paths")
    except subprocess.CalledProcessError:
        return
    head_blobs = {}
    for entry in tree.split(b"\0"):
        if entry:
            meta, path = entry.split(b"\t", 1)
            head_blobs[path.decode()] = meta.split()[2].decode()
    disk_blobs = dict(zip(candidates, on_disk.decode().split()))
    kept = 0
    for rel in candidates:
        atime, mtime = state["mtimes"][rel]
        if head_blobs.get(rel) is None or head_blobs.get(rel) != disk_blobs.get(rel):
            continue
        path = os.path.join(upstream, rel)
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
