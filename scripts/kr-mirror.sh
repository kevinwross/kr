#!/bin/sh
# Refresh a native-ext4 mirror of the merged kr tree, for Linux builds.
#
#   kr-mirror.sh [<repo>] [--source DIR] [--mirror-root DIR] [--wait SECONDS]
#
# A WSL build on /mnt/c carries host paths in its debug data and its timestamps are
# too coarse for an incremental build, so Linux builds run in a mirror and edits
# happen on Windows. The mirror is disposable: this script owns its contents and
# deletes whatever is not in the source. It is never committed.
#
# One mirror is refreshed by one process at a time. The lock is a file beside the
# mirror, taken with flock and held for the whole rsync, so a second agent either
# waits (--wait) or stops with a sentence naming the holder's pid.
set -eu

repo="kr"
source_root=""
mirror_root="${HOME}/mirrors"
wait_s=0

while [ $# -gt 0 ]; do
    case "$1" in
        --source) source_root="${2:-}"; shift 2 ;;
        --mirror-root) mirror_root="${2:-}"; shift 2 ;;
        --wait) wait_s="${2:-}"; shift 2 ;;
        -h|--help)
            echo "usage: kr-mirror.sh [<repo>] [--source DIR] [--mirror-root DIR] [--wait SECONDS]" >&2
            exit 0 ;;
        -*) echo "kr-mirror: unknown option '$1'" >&2; exit 2 ;;
        *) repo="$1"; shift ;;
    esac
done

if ! command -v rsync >/dev/null 2>&1; then
    echo "kr-mirror: rsync was not found on PATH" >&2
    exit 1
fi

# The default source is the Windows checkout of the same name. The Windows user is
# not the Linux user, so it is discovered rather than assumed.
if [ -z "$source_root" ]; then
    matches=$(ls -d /mnt/c/Users/*/repos/"$repo" 2>/dev/null || true)
    count=$(printf '%s\n' "$matches" | grep -c . || true)
    if [ "$count" -ne 1 ]; then
        echo "kr-mirror: could not pick a Windows checkout of '$repo' ($count candidates); pass --source DIR" >&2
        exit 1
    fi
    source_root="$matches"
fi
if [ ! -d "$source_root" ]; then
    echo "kr-mirror: source '$source_root' does not exist; pass --source" >&2
    exit 1
fi
case "$source_root" in
    /mnt/*) ;;
    *)
        echo "kr-mirror: source '$source_root' is already native; there is nothing to mirror" >&2
        exit 2 ;;
esac

mirror="$mirror_root/$repo"
lock="$mirror_root/$repo.lock"
mkdir -p "$mirror_root"

# Open for append: a second process waiting for the lock must not truncate the
# pid the holder published. The holder truncates once, after taking the lock.
exec 9>>"$lock"
if ! flock -w "$wait_s" 9; then
    # The holder publishes its pid immediately after acquiring the lock; allow a
    # short window for that write instead of reporting an empty holder.
    holder=""
    tries=0
    while [ -z "$holder" ] && [ "$tries" -lt 20 ]; do
        holder=$(tail -n 1 "$lock" 2>/dev/null || true)
        [ -n "$holder" ] && break
        sleep 0.1
        tries=$((tries + 1))
    done
    echo "kr-mirror: '$mirror' is being refreshed by another process (pid ${holder:-unknown}); pass --wait SECONDS to queue instead of failing" >&2
    exit 1
fi
cleanup_lock() { : > "$lock" 2>/dev/null || true; }
trap cleanup_lock EXIT HUP INT TERM
: > "$lock"
printf '%s\n' "$$" >&9

# build/ is excluded at every depth: the root build directory and the components'
# own standalone build directories are host output, not inputs. .git is excluded
# as a directory or as a worktree's pointer file (`.git` is a file in a linked
# worktree, and a copied pointer would make the mirror claim to be a working
# tree), and scratch logs are excluded too; everything else is a build input, so
# it is copied even when a component would not look at it (the tests read the
# fixture trees).
# --checksum --no-times: compare content, and stamp transferred files with the
# current time, so a refreshed file can never look older than the object built
# from its previous version.
echo "kr-mirror: $source_root -> $mirror"
rsync -a --checksum --no-times --delete \
    --exclude 'build/' --exclude 'bin/' --exclude '.git' --exclude '.tmp/' --exclude '*.tmp' \
    "$source_root"/ "$mirror"/

# The mirror is never a working tree: the source's bin/ holds Windows
# executables (the mirror's bin/ is Linux build output), and a stale .git pointer
# copied before the exclude change is removed so the mirror cannot half-resolve
# git state. Gates export the source checkout's GIT_DIR/GIT_WORK_TREE instead.
rm -rf "$mirror/bin" "$mirror/.git"

echo "kr-mirror: refreshed (lock held by $$)"
