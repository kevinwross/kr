#!/bin/bash
# The merged tree's Linux gate: configure, build and test one or more presets.
#
# Usage: scripts/gate-linux.sh [--preset <name>]... [--skip-tests] [--sanitize]
#                             [--no-collect] [--in-place]
#                             [--exclude-label <label-regex>] [--ccache]
#
# Default: linux-gcc-debug (the batch-gate Linux row). A batch gate runs Windows
# Debug and this row; a milestone gate adds linux-gcc-release and linux-sanitize.
# A failing preset does not stop the others: the whole picture is more useful than
# the first error, and the exit code says whether anything failed.
#
# --no-collect configures with KR_BIN_COLLECT=OFF so the build does not fill the
# canonical collection, and skips the collection check. scripts/gate-x64.sh uses
# it so the collections are refreshed from the verified build trees only at the
# end; a standalone row still fills the collection as before.
#
# Linux builds run from the ext4 mirror, never from /mnt/c: a mount build carries
# mount paths in its debug data and has too-coarse timestamps for an incremental
# build. Started from a /mnt path, this script refreshes ~/mirrors/kr and
# re-executes itself there; --in-place opts out for the rare mount build.
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1

IN_PLACE=0
for argument in "$@"; do
    if [ "$argument" = "--in-place" ]; then IN_PLACE=1; fi
done
case "$ROOT" in
    /mnt/*)
        if [ "$IN_PLACE" = "1" ]; then
            echo "gate-linux: building on $ROOT (--in-place): debug paths will carry the mount" >&2
        else
            MIRROR_TOOL="${KR_MIRROR_TOOL:-$ROOT/scripts/kr-mirror.sh}"
            if [ ! -f "$MIRROR_TOOL" ]; then
                echo "gate-linux: $ROOT is a /mnt path and no mirror tool was found at '$MIRROR_TOOL'; set KR_MIRROR_TOOL or pass --in-place" >&2
                exit 2
            fi
            sh "$MIRROR_TOOL" --wait 600 >&2
            MIRROR="$HOME/mirrors/kr"
            echo "gate-linux: source was $ROOT; building from the mirror at $MIRROR" >&2
            exec bash "$MIRROR/scripts/gate-linux.sh" "$@"
        fi
        ;;
esac

# GCC 15 in this WSL image intermittently segfaults while garbage-collecting, so
# the x86_64 rows stay at eight jobs (migration.md §7.1a).
CORES="$(nproc 2>/dev/null || echo 4)"
if [ "$(uname -m 2>/dev/null || echo unknown)" = "x86_64" ]; then
    JOBS=8
else
    JOBS="$CORES"
fi
[ "$JOBS" -lt 1 ] && JOBS=1

PRESETS="linux-gcc-debug"
SKIP_TESTS=0
SKIP_DOCTOR=0
NO_COLLECT=0
EXCLUDE_LABEL=""
USE_CCACHE=0
while [ $# -gt 0 ]; do
    case "$1" in
        --preset) shift; PRESETS="${1:-}";;
        --preset=*) PRESETS="${1#--preset=}";;
        --skip-tests) SKIP_TESTS=1;;
        --skip-doctor) SKIP_DOCTOR=1;;
        --sanitize) PRESETS="$PRESETS linux-sanitize";;
        --no-collect) NO_COLLECT=1;;
        --in-place) ;;
        --exclude-label)
            shift
            EXCLUDE_LABEL="${1:-}"
            [ -n "$EXCLUDE_LABEL" ] || {
                echo "gate-linux: --exclude-label needs a value" >&2
                exit 2
            }
            ;;
        --exclude-label=*) EXCLUDE_LABEL="${1#--exclude-label=}" ;;
        --ccache) USE_CCACHE=1 ;;
        *) echo "gate-linux: unknown option '$1'" >&2; exit 2;;
    esac
    shift
done

if [ "$SKIP_DOCTOR" = "0" ]; then
    if ! sh "$ROOT/scripts/doctor.sh"; then
        echo "gate-linux: doctor failed" >&2
        exit 1
    fi
fi

FAILED=0
for preset in $PRESETS; do
    echo "== preset $preset"
    if [ "$USE_CCACHE" = "1" ] && ! command -v ccache >/dev/null 2>&1; then
        echo "gate-linux: --ccache requested but ccache is not on PATH" >&2
        FAILED=1
        continue
    fi
    set -- --preset "$preset"
    if [ "$NO_COLLECT" = "1" ]; then
        set -- "$@" -DKR_BIN_COLLECT=OFF
    fi
    if [ "$USE_CCACHE" = "1" ]; then
        set -- "$@" -DCMAKE_CXX_COMPILER_LAUNCHER=ccache
    fi
    if ! cmake "$@" >&2; then
        echo "gate-linux: configure failed for $preset" >&2
        FAILED=1
        continue
    fi
    build_log="$(mktemp)"
    if ! cmake --build --preset "$preset" -- -j "$JOBS" >"$build_log" 2>&1; then
        echo "gate-linux: build failed for $preset" >&2
        tail -20 "$build_log" >&2
        rm -f "$build_log"
        FAILED=1
        continue
    fi
    tail -3 "$build_log"
    rm -f "$build_log"

    # The canonical collections (root CMakeLists kr_bin): Release -> bin/,
    # Debug -> bin/debug/. Only the default presets fill them; the clang and
    # sanitizer check builds set KR_BIN_COLLECT=OFF. --no-collect leaves them
    # alone for the caller to refresh from the verified build tree after every
    # row has passed.
    if [ "$NO_COLLECT" = "1" ]; then
        echo "gate-linux: --no-collect: $preset left the canonical collection untouched"
    else
        case "$preset" in
            linux-gcc-release) _collection=bin ;;
            linux-gcc-debug) _collection=bin/debug ;;
            *) _collection= ;;
        esac
        if [ -n "$_collection" ]; then
            for _name in krc krld kr32 kr216 kr232; do
                if [ ! -x "$ROOT/$_collection/$_name" ]; then
                    echo "gate-linux: $_collection/$_name is missing after the build" >&2
                    FAILED=1
                fi
            done
            echo "gate-linux: $_collection/ holds the current executables"
        fi
    fi
    if [ "$SKIP_TESTS" = "0" ]; then
        if [ -n "$EXCLUDE_LABEL" ]; then
            echo "gate-linux: excluding CTest labels matching '$EXCLUDE_LABEL'"
            if ! ctest --preset "$preset" -LE "$EXCLUDE_LABEL"; then
                echo "gate-linux: tests failed for $preset" >&2
                FAILED=1
                continue
            fi
            if ! sh "$ROOT/scripts/assert-rows.sh" "$preset" --exclude-label "$EXCLUDE_LABEL"; then
                echo "gate-linux: row counts differ from scripts/row-counts.tsv (quick section)" >&2
                FAILED=1
                continue
            fi
        else
            if ! ctest --preset "$preset"; then
                echo "gate-linux: tests failed for $preset" >&2
                FAILED=1
                continue
            fi
            if ! sh "$ROOT/scripts/assert-rows.sh" "$preset"; then
                echo "gate-linux: row counts differ from scripts/row-counts.tsv" >&2
                FAILED=1
                continue
            fi
        fi
    fi
    echo "gate-linux: $preset PASS"
done

if [ "$FAILED" -ne 0 ]; then
    echo "gate-linux: FAILED" >&2
    exit 1
fi
echo "gate-linux: PASS"
