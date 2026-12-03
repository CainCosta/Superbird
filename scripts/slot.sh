#!/usr/bin/env bash
# Reusable build worktrees ("slots") so parallel work doesn't start every build from scratch.
#
#   ./scripts/slot.sh acquire <branch> [owner]   Claim a slot, check out <branch> there, print its path
#   ./scripts/slot.sh release <path|number>       Free a slot (keeps its checkout and build dir)
#   ./scripts/slot.sh list                        Show slots, their branch and who holds them
#
# Slots live next to the main checkout as Superbird-slot-1..N (SUPERBIRD_SLOTS, default 4). Each keeps
# its own upstream/Build/<preset>, so switching a slot to another branch is an incremental build, and
# ccache covers the rest. A slot already on <branch> is preferred. A claim older than
# SUPERBIRD_SLOT_TTL_HOURS (default 12) counts as abandoned and can be taken over.
#
# <branch> is checked out from origin/<branch> when it exists there, otherwise created from origin/main.
# A slot with uncommitted changes is never switched.
#
# Works with macOS's stock bash 3.2.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
COMMON_GIT_DIR="$(git -C "$ROOT_DIR" rev-parse --path-format=absolute --git-common-dir)"
MAIN_ROOT="$(dirname "$COMMON_GIT_DIR")"
SLOT_PARENT="$(dirname "$MAIN_ROOT")"
SLOT_PREFIX="$(basename "$MAIN_ROOT")-slot-"
LOCK_DIR="$COMMON_GIT_DIR/superbird-slots"
SLOTS="${SUPERBIRD_SLOTS:-4}"
TTL_SECONDS=$(( ${SUPERBIRD_SLOT_TTL_HOURS:-12} * 3600 ))

mkdir -p "$LOCK_DIR"

usage() {
    sed -n '2,15p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2
    exit 2
}

slot_path() { echo "$SLOT_PARENT/$SLOT_PREFIX$1"; }
lock_file() { echo "$LOCK_DIR/slot-$1.lock"; }

file_mtime() {
    if [[ "$(uname -s)" == "Darwin" ]]; then stat -f %m "$1"; else stat -c %Y "$1"; fi
}

# 0 if slot $1 is claimed by someone else and the claim is still fresh.
is_held() {
    local lock owner
    lock="$(lock_file "$1")"
    [[ -f "$lock" ]] || return 1
    owner="$(sed -n 1p "$lock")"
    [[ -n "${2:-}" && "$owner" == "$2" ]] && return 1
    (( $(date +%s) - $(file_mtime "$lock") < TTL_SECONDS ))
}

slot_branch() {
    local path
    path="$(slot_path "$1")"
    [[ -d "$path" ]] || { echo "-"; return; }
    git -C "$path" rev-parse --abbrev-ref HEAD 2>/dev/null || echo "?"
}

cmd_list() {
    local n lock state
    for (( n = 1; n <= SLOTS; n++ )); do
        lock="$(lock_file "$n")"
        if is_held "$n"; then
            state="held by $(sed -n 1p "$lock") since $(sed -n 2p "$lock")"
        elif [[ -f "$lock" ]]; then
            state="free (stale claim by $(sed -n 1p "$lock"))"
        else
            state="free"
        fi
        printf '%s  %-40s %s\n' "$(slot_path "$n")" "$(slot_branch "$n")" "$state"
    done
}

# Serialize slot selection, claiming and releasing across processes with a kernel flock on fd 9.
# The lock belongs to this shell's open file, so the kernel drops it if the process dies, and
# closing fd 9 releases it exactly once.
take_mutex() {
    exec 9>>"$LOCK_DIR/.mutex"
    python3 -c '
import fcntl, sys
try:
    fcntl.flock(9, fcntl.LOCK_EX | fcntl.LOCK_NB)
except BlockingIOError:
    print("[superbird] Waiting for another slot.sh to finish...", file=sys.stderr)
    fcntl.flock(9, fcntl.LOCK_EX)
'
}
# Unlock explicitly too: a child that inherited fd 9 (an fsmonitor daemon, say) would otherwise
# keep the lock alive after the shell closes its copy.
drop_mutex() {
    python3 -c 'import fcntl; fcntl.flock(9, fcntl.LOCK_UN)' 2>/dev/null || true
    exec 9>&-
}

# 0 if slot $1's checkout or its upstream/ has local changes.
slot_dirty() {
    local path
    path="$(slot_path "$1")"
    [[ -d "$path" ]] || return 1
    [[ -n "$(git -C "$path" status --porcelain --ignore-submodules=all 2>/dev/null)" ]] && return 0
    [[ -e "$path/upstream/.git" && -n "$(git -C "$path/upstream" status --porcelain --untracked-files=no 2>/dev/null)" ]]
}

CLAIM_SLOT=""
CLAIM_TOKEN=""
# Remove our claim, but only while it is still ours.
drop_claim() {
    local lock
    [[ -n "$CLAIM_SLOT" ]] || return 0
    lock="$(lock_file "$CLAIM_SLOT")"
    take_mutex
    if [[ -f "$lock" && "$(sed -n 3p "$lock")" == "$CLAIM_TOKEN" ]]; then rm -f "$lock"; fi
    drop_mutex
    CLAIM_SLOT=""
}

cmd_acquire() {
    local branch="${1:-}" owner="${2:-${USER:-unknown}-$$}" n pick="" path start other pin
    [[ -n "$branch" ]] || usage
    if [[ "$branch" == -* ]] || ! git check-ref-format --branch "$branch" >/dev/null 2>&1; then
        echo "[superbird] '$branch' is not a valid branch name." >&2
        exit 1
    fi

    other="$(git -C "$MAIN_ROOT" worktree list --porcelain | awk -v ref="branch refs/heads/$branch" -v prefix="worktree $SLOT_PARENT/$SLOT_PREFIX" \
        '/^worktree /{wt=$0} $0==ref && index(wt, prefix)!=1 {sub(/^worktree /,"",wt); print wt}')"
    if [[ -n "$other" ]]; then
        echo "[superbird] '$branch' is already checked out in $other; build there instead." >&2
        exit 1
    fi

    # Prefer a free slot already on this branch, then any free clean slot that exists, then a new one.
    take_mutex
    trap 'drop_mutex' EXIT
    for (( n = 1; n <= SLOTS; n++ )); do
        if ! is_held "$n" "$owner" && [[ "$(slot_branch "$n")" == "$branch" ]] && ! slot_dirty "$n"; then pick="$n"; break; fi
    done
    if [[ -z "$pick" ]]; then
        for (( n = 1; n <= SLOTS; n++ )); do
            if ! is_held "$n" "$owner" && [[ -d "$(slot_path "$n")" ]] && ! slot_dirty "$n"; then pick="$n"; break; fi
        done
    fi
    if [[ -z "$pick" ]]; then
        for (( n = 1; n <= SLOTS; n++ )); do
            if ! is_held "$n" "$owner" && [[ ! -d "$(slot_path "$n")" ]]; then pick="$n"; break; fi
        done
    fi
    if [[ -z "$pick" ]]; then
        trap - EXIT
        drop_mutex
        echo "[superbird] No free clean slot out of $SLOTS:" >&2
        cmd_list >&2
        echo "  Wait for one, release one, or raise SUPERBIRD_SLOTS." >&2
        exit 1
    fi
    CLAIM_SLOT="$pick"
    CLAIM_TOKEN="$$-$RANDOM-$(date +%s)"
    printf '%s\n%s\n%s\n' "$owner" "$(date '+%Y-%m-%d %H:%M')" "$CLAIM_TOKEN" > "$(lock_file "$pick")"
    trap 'drop_claim' EXIT
    drop_mutex
    path="$(slot_path "$pick")"

    git -C "$MAIN_ROOT" fetch -q origin main
    if git -C "$MAIN_ROOT" ls-remote --exit-code origin "refs/heads/$branch" >/dev/null 2>&1; then
        git -C "$MAIN_ROOT" fetch -q origin "+refs/heads/$branch:refs/remotes/origin/$branch"
        start="origin/$branch"
    else
        start="origin/main"
    fi

    if [[ ! -d "$path" ]]; then
        echo "[superbird] Creating slot $pick at $path..." >&2
        git -C "$MAIN_ROOT" worktree add -q --detach "$path" "$start" >&2
    fi
    if [[ ! -e "$path/upstream/.git" ]]; then
        git -C "$path" submodule update --init --depth 1 >&2
    fi

    if [[ "$(slot_branch "$pick")" != "$branch" ]]; then
        if git -C "$path" show-ref --verify -q "refs/heads/$branch"; then
            # Keep the local branch as it is: it may hold commits that aren't pushed.
            git -C "$path" checkout -q "$branch" >&2
        else
            git -C "$path" checkout -q -b "$branch" "$start" >&2
        fi
    fi
    if [[ "$start" == "origin/$branch" ]] && ! git -C "$path" merge -q --ff-only "$start" >&2; then
        echo "[superbird] Local '$branch' and $start have diverged; slot $pick is on the local branch." >&2
        exit 1
    fi
    # The pinned upstream commit may differ between branches.
    pin="$(git -C "$path" ls-tree HEAD upstream | awk '{print $3}')"
    if ! git -C "$path/upstream" cat-file -e "$pin^{commit}" 2>/dev/null; then
        git -C "$path/upstream" fetch -q --depth 1 origin "$pin" >&2
    fi

    trap - EXIT
    echo "[superbird] Slot $pick ready on '$branch' for $owner. Build with: make -C $path build" >&2
    echo "$path"
}

cmd_release() {
    local arg="${1:-}" n
    [[ -n "$arg" ]] || usage
    if [[ "$arg" =~ ^[0-9]+$ ]]; then
        n="$arg"
    else
        arg="$(cd "$arg" && pwd)"
        n="${arg##*"$SLOT_PREFIX"}"
        [[ "$n" =~ ^[0-9]+$ ]] || { echo "[superbird] $arg is not a slot." >&2; exit 1; }
    fi
    take_mutex
    rm -f "$(lock_file "$n")"
    drop_mutex
    echo "[superbird] Released slot $n." >&2
}

case "${1:-}" in
    acquire) shift; cmd_acquire "$@" ;;
    release) shift; cmd_release "$@" ;;
    list)    cmd_list ;;
    *)       usage ;;
esac
