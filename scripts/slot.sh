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

cmd_acquire() {
    local branch="${1:-}" owner="${2:-${USER:-unknown}-$$}" n pick="" path
    [[ -n "$branch" ]] || usage

    # Prefer a free slot already on this branch, then any free slot that exists, then a new one.
    for (( n = 1; n <= SLOTS; n++ )); do
        if ! is_held "$n" "$owner" && [[ "$(slot_branch "$n")" == "$branch" ]]; then pick="$n"; break; fi
    done
    if [[ -z "$pick" ]]; then
        for (( n = 1; n <= SLOTS; n++ )); do
            if ! is_held "$n" "$owner" && [[ -d "$(slot_path "$n")" ]]; then pick="$n"; break; fi
        done
    fi
    if [[ -z "$pick" ]]; then
        for (( n = 1; n <= SLOTS; n++ )); do
            if ! is_held "$n" "$owner"; then pick="$n"; break; fi
        done
    fi
    if [[ -z "$pick" ]]; then
        echo "[superbird] All $SLOTS slots are busy:" >&2
        cmd_list >&2
        echo "  Wait for one, or raise SUPERBIRD_SLOTS." >&2
        exit 1
    fi

    printf '%s\n%s\n' "$owner" "$(date '+%Y-%m-%d %H:%M')" > "$(lock_file "$pick")"
    trap 'rm -f "$(lock_file "$pick")"' ERR
    path="$(slot_path "$pick")"

    git -C "$MAIN_ROOT" fetch -q origin main
    if git -C "$MAIN_ROOT" ls-remote --exit-code --heads origin "$branch" >/dev/null 2>&1; then
        git -C "$MAIN_ROOT" fetch -q origin "$branch"
        start="origin/$branch"
    else
        start="origin/main"
    fi

    if [[ ! -d "$path" ]]; then
        echo "[superbird] Creating slot $pick at $path..." >&2
        git -C "$MAIN_ROOT" worktree add -q --detach "$path" "$start" >&2
        git -C "$path" submodule update --init --depth 1 >&2
    fi

    if [[ -n "$(git -C "$path" status --porcelain --ignore-submodules=all)" ]]; then
        rm -f "$(lock_file "$pick")"
        echo "[superbird] Slot $pick ($path) has uncommitted changes; not switching it." >&2
        git -C "$path" status --short --ignore-submodules=all >&2
        exit 1
    fi

    other="$(git -C "$MAIN_ROOT" worktree list --porcelain | awk -v ref="branch refs/heads/$branch" -v me="worktree $path" \
        '/^worktree /{wt=$0} $0==ref && wt!=me {sub(/^worktree /,"",wt); print wt}')"
    if [[ -n "$other" ]]; then
        rm -f "$(lock_file "$pick")"
        echo "[superbird] '$branch' is already checked out in $other; build there instead." >&2
        exit 1
    fi

    if [[ "$(slot_branch "$pick")" == "$branch" ]]; then
        git -C "$path" merge -q --ff-only "$start" >&2 2>/dev/null || true
    else
        git -C "$path" checkout -q -B "$branch" "$start" >&2
    fi
    # The pinned upstream commit may differ between branches.
    pin="$(git -C "$path" ls-tree HEAD upstream | awk '{print $3}')"
    if ! git -C "$path/upstream" cat-file -e "$pin^{commit}" 2>/dev/null; then
        git -C "$path/upstream" fetch -q --depth 1 origin "$pin" >&2
    fi

    trap - ERR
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
    rm -f "$(lock_file "$n")"
    echo "[superbird] Released slot $n." >&2
}

case "${1:-}" in
    acquire) shift; cmd_acquire "$@" ;;
    release) shift; cmd_release "$@" ;;
    list)    cmd_list ;;
    *)       usage ;;
esac
