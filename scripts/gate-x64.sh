#!/bin/bash
# The x64 gate's Linux half: the four Linux x64 presets, one suite at a time,
# from the ext4 mirror when started from a /mnt checkout, then the canonical
# collections refreshed from the verified builds. gate-x64.ps1 runs this in WSL
# after the Windows rows and reports all six rows; on a native Linux x64 host it
# is the x64 entry point and runs the four Linux rows (the MSVC rows are not
# reachable there). ARM64 is outside this x64 gate: use scripts/gate-arm64.ps1
# (see docs/arm64-build-test.md); no ARM64 step runs here.
#
# Usage: scripts/gate-x64.sh [--plan] [--revision SHA] [--skip-canonical]
#                            [--stop-running] [--log-dir DIR] [--batch]
#
# --plan prints every action and changes nothing; it exits non-zero when a real
# run would refuse before the first build. --revision asserts HEAD is that
# commit. A mirror has no .git, so when this script re-executes in the mirror it
# exports the source checkout's GIT_DIR/GIT_WORK_TREE for the build and the
# refresh: the built Linux krc then reports the verified revision instead of
# "unknown", and refresh-canonical-bins.sh can verify it.
#
# The gate deletes its four preset build trees, runs the four rows in order and
# stops at the first failure with a summary; a failing row leaves the canonical
# collections untouched. Only when all four rows pass at the same clean revision
# does it refresh the mirror's bin and bin/debug collections and check them.
set -u
set -o pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1

PLAN=0
REVISION=""
SKIP_CANONICAL=0
STOP_RUNNING=0
LOG_DIR=""
BATCH=0
ORIGINAL_ARGS=("$@")

usage() {
    sed -n '2,22p' "$0" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
    case "$1" in
        --plan|--what-if) PLAN=1 ;;
        --revision)
            shift
            REVISION="${1:-}"
            [ -n "$REVISION" ] || { echo "gate-x64: --revision needs a value" >&2; exit 2; }
            ;;
        --revision=*) REVISION="${1#--revision=}" ;;
        --skip-canonical) SKIP_CANONICAL=1 ;;
        --batch) BATCH=1 ;;
        --stop-running) STOP_RUNNING=1 ;;
        --log-dir)
            shift
            LOG_DIR="${1:-}"
            [ -n "$LOG_DIR" ] || { echo "gate-x64: --log-dir needs a value" >&2; exit 2; }
            ;;
        --log-dir=*) LOG_DIR="${1#--log-dir=}" ;;
        -h|--help) usage; exit 0 ;;
        *) echo "gate-x64: unknown option '$1'" >&2; exit 2 ;;
    esac
    shift
done

if [ "$BATCH" = "1" ]; then
    PRESETS="linux-gcc-debug"
    SKIP_CANONICAL=1
else
    PRESETS="linux-gcc-debug linux-clang-debug linux-sanitize linux-gcc-release"
fi
SOURCE_IS_MNT=0
case "$ROOT" in
    /mnt/*) SOURCE_IS_MNT=1 ;;
esac
SOURCE_ROOT="${KR_GATE_X64_SOURCE:-$ROOT}"
if [ "$SOURCE_IS_MNT" = "1" ]; then
    TARGET_ROOT="${HOME}/mirrors/kr"
else
    TARGET_ROOT="$ROOT"
fi

HEAD_FULL=""
DEFAULT_TOTAL=""
SANITIZE_TOTAL=""
PROBLEM_COUNT=0
CANONICAL_STATUS="not run"
declare -A ROW_STATUS=()
declare -A ROW_COUNT=()
for preset in $PRESETS; do
    ROW_STATUS["$preset"]="not run"
    ROW_COUNT["$preset"]=""
done

problem() {
    echo "gate-x64: REFUSED: $*" >&2
    PROBLEM_COUNT=$((PROBLEM_COUNT + 1))
}

fail() {
    echo "gate-x64: REFUSED: $*" >&2
    exit 1
}

expected_total_for() {
    case "$1" in
        linux-sanitize) printf '%s' "$SANITIZE_TOTAL" ;;
        *) printf '%s' "$DEFAULT_TOTAL" ;;
    esac
}

print_plan() {
    echo ""
    echo "== gate-x64 plan (Linux x64 half; ARM64 handled separately)"
    echo "source: $SOURCE_ROOT"
    if [ "$SOURCE_IS_MNT" = "1" ]; then
        echo "mirror: $TARGET_ROOT (would be refreshed with scripts/kr-mirror.sh --source $SOURCE_ROOT --wait 600)"
    elif [ "$ROOT" != "$SOURCE_ROOT" ]; then
        echo "mirror: $ROOT (refreshed from $SOURCE_ROOT)"
    else
        echo "host: native Linux x64 checkout at $ROOT"
    fi
    echo "revision: ${HEAD_FULL:-unknown}"
    echo "expected rows: linux-gcc-debug/clang-debug/gcc-release ${DEFAULT_TOTAL:-?}; linux-sanitize ${SANITIZE_TOTAL:-?} (scripts/row-counts.tsv)"
    echo "would delete build trees:"
    for preset in $PRESETS; do
        echo "  $TARGET_ROOT/build/$preset"
    done
    echo "would run (one suite at a time, from $TARGET_ROOT):"
    for preset in $PRESETS; do
        echo "  bash scripts/gate-linux.sh --preset $preset --no-collect"
    done
    if [ "$SKIP_CANONICAL" = "1" ]; then
        echo "would skip the canonical refresh (--skip-canonical)"
    else
        echo "would refresh the canonical collections only after all four rows pass at the same clean revision:"
        extra=""
        [ "$STOP_RUNNING" = "1" ] && extra=" --stop-running"
        for config in Debug Release; do
            case "$config" in
                Debug) sub="linux-gcc-debug" ;;
                *) sub="linux-gcc-release" ;;
            esac
            echo "  bash scripts/refresh-canonical-bins.sh --configuration $config --skip-build --build-dir build/$sub --revision ${HEAD_FULL:-<sha>}$extra"
        done
        echo "  bash scripts/refresh-canonical-bins.sh --check --configuration Debug,Release --revision ${HEAD_FULL:-<sha>}"
    fi
    if [ -n "$LOG_DIR" ]; then
        echo "logs: $LOG_DIR"
    else
        echo "logs: $TARGET_ROOT/build/gate-x64/<UTC stamp>/"
    fi
    echo "ARM64: outside this x64 gate (use scripts/gate-arm64.ps1; see docs/arm64-build-test.md)"
}

print_summary() {
    local outcome="$1"
    local reason="${2:-}"
    local preset status count
    echo ""
    echo "gate-x64: summary ($outcome; revision ${HEAD_FULL:-unknown})"
    printf '%-22s %-9s %s\n' 'row' 'result' 'rows'
    for preset in $PRESETS; do
        status="${ROW_STATUS[$preset]:-not run}"
        count="${ROW_COUNT[$preset]:-}"
        if [ -n "$count" ]; then
            printf '%-22s %-9s %s\n' "$preset" "$status" "$count"
        else
            printf '%-22s %-9s\n' "$preset" "$status"
        fi
    done
    printf '%-22s %s\n' 'canonical Linux' "${CANONICAL_STATUS:-not run}"
    printf '%-22s %s\n' 'ARM64' 'outside x64 gate (see docs/arm64-build-test.md)'
    if [ -n "${LOG_DIR:-}" ]; then
        printf '%-22s %s\n' 'logs' "$LOG_DIR"
    fi
    if [ -n "$reason" ]; then
        echo ""
        echo "reason: $reason"
    fi
}

abort_gate() {
    print_summary FAIL "$1"
    echo "gate-x64: FAILED" >&2
    exit 1
}

preflight() {
    local tool status count preview expected
    PROBLEM_COUNT=0
    HEAD_FULL=""
    DEFAULT_TOTAL=""
    SANITIZE_TOTAL=""

    for tool in git cmake ctest ninja g++ clang++ sha256sum; do
        command -v "$tool" >/dev/null 2>&1 || problem "$tool is not on PATH; the Linux gate needs it"
    done
    if [ "$SOURCE_IS_MNT" = "1" ]; then
        command -v rsync >/dev/null 2>&1 || problem "rsync is not on PATH; the /mnt checkout needs it to refresh the mirror"
    fi

    for script in scripts/gate-linux.sh scripts/assert-rows.sh scripts/refresh-canonical-bins.sh scripts/doctor.sh scripts/row-counts.tsv; do
        [ -f "$ROOT/$script" ] || problem "$ROOT/$script is missing"
    done
    if [ "$SOURCE_IS_MNT" = "1" ]; then
        [ -f "$ROOT/scripts/kr-mirror.sh" ] || problem "$ROOT/scripts/kr-mirror.sh is missing"
    fi

    if [ -f "$ROOT/scripts/row-counts.tsv" ]; then
        DEFAULT_TOTAL="$(awk -v section='[default]' '
            $0 == section { inside = 1; next }
            /^\[/ { inside = 0 }
            inside && $1 == "total" { print $2; exit }
        ' "$ROOT/scripts/row-counts.tsv")"
        LINUX_TOTAL="$(awk -v section='[linux]' '
            $0 == section { inside = 1; next }
            /^\[/ { inside = 0 }
            inside && $1 == "total" { print $2; exit }
        ' "$ROOT/scripts/row-counts.tsv")"
        [ -n "$LINUX_TOTAL" ] && DEFAULT_TOTAL="$LINUX_TOTAL"
        SANITIZE_TOTAL="$(awk -v section='[sanitize]' '
            $0 == section { inside = 1; next }
            /^\[/ { inside = 0 }
            inside && $1 == "total" { print $2; exit }
        ' "$ROOT/scripts/row-counts.tsv")"
        [ -n "$DEFAULT_TOTAL" ] || problem "scripts/row-counts.tsv has no [default] or [linux] total; the row-count assertion cannot run"
        [ -n "$SANITIZE_TOTAL" ] || problem "scripts/row-counts.tsv has no [sanitize] total; the row-count assertion cannot run"
    fi

    if ! command -v git >/dev/null 2>&1; then
        problem "git is not on PATH; the gate records the revision and requires a clean tree"
    elif ! git -C "$SOURCE_ROOT" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
        problem "$SOURCE_ROOT is not a git working tree; a gate is evidence for a committed revision"
    else
        HEAD_FULL="$(git -C "$SOURCE_ROOT" rev-parse HEAD 2>/dev/null || true)"
        if [ -z "$HEAD_FULL" ]; then
            problem "git cannot read HEAD in $SOURCE_ROOT"
        else
            status="$(git -C "$SOURCE_ROOT" status --porcelain 2>/dev/null || true)"
            if [ -n "$status" ]; then
                count="$(printf '%s\n' "$status" | grep -c .)"
                preview="$(printf '%s\n' "$status" | head -n 6 | cut -c4- | tr '\n' ',' | sed 's/,$//')"
                problem "the working tree is not clean ($count path(s): $preview). Commit or stash first: a clean gate is evidence for a committed revision, not for uncommitted work"
            fi
            if [ -n "$REVISION" ]; then
                expected="$(git -C "$SOURCE_ROOT" rev-parse --verify "${REVISION}^{commit}" 2>/dev/null || true)"
                if [ -z "$expected" ]; then
                    problem "--revision '$REVISION' is not a commit in $SOURCE_ROOT"
                elif [ "$expected" != "$HEAD_FULL" ]; then
                    problem "HEAD is $HEAD_FULL but --revision resolves to $expected; the tree must be at the revision the gate records"
                fi
            fi
        fi
    fi

    if [ -f "$ROOT/scripts/doctor.sh" ]; then
        echo "== gate-x64 doctor (Linux)"
        if ! sh "$ROOT/scripts/doctor.sh"; then
            problem "scripts/doctor.sh failed; fix the missing tool and re-run"
        fi
    fi

    if [ "$SOURCE_IS_MNT" = "1" ]; then
        if [ -d "$HOME/mirrors" ]; then
            [ -w "$HOME/mirrors" ] || problem "$HOME/mirrors is not writable; the mirror cannot be refreshed"
        else
            [ -w "$HOME" ] || problem "$HOME is not writable; the mirror root cannot be created"
        fi
    fi
}

tip_unchanged() {
    TIP_ERROR=""
    local status count preview head
    if ! command -v git >/dev/null 2>&1; then
        TIP_ERROR="git is not on PATH; the gate cannot verify the tip"
        return 1
    fi
    status="$(git -C "$SOURCE_ROOT" status --porcelain 2>/dev/null)" || {
        TIP_ERROR="git cannot read the working-tree status in $SOURCE_ROOT"
        return 1
    }
    if [ -n "$status" ]; then
        count="$(printf '%s\n' "$status" | grep -c .)"
        preview="$(printf '%s\n' "$status" | head -n 6 | cut -c4- | tr '\n' ',' | sed 's/,$//')"
        TIP_ERROR="the working tree changed during the gate ($count path(s): $preview); the run is not evidence for a clean tip"
        return 1
    fi
    head="$(git -C "$SOURCE_ROOT" rev-parse HEAD 2>/dev/null || true)"
    if [ "$head" != "$HEAD_FULL" ]; then
        TIP_ERROR="HEAD moved from $HEAD_FULL to ${head:-unknown} during the gate"
        return 1
    fi
    return 0
}

extract_rows() { # <log> <preset>
    sed -n "s/^assert-rows: $2 matches scripts\/row-counts\.tsv.*(\([0-9][0-9]*\) rows)\$/\1/p" "$1" | tail -n 1
}

preflight

if [ "$PLAN" = "1" ]; then
    print_plan
    if [ "$PROBLEM_COUNT" -gt 0 ]; then
        echo "gate-x64: plan: a real run would refuse before the first build; nothing was built, deleted, tested or written" >&2
        exit 1
    fi
    echo "gate-x64: plan: preflight clean; nothing was built, deleted, tested or written"
    exit 0
fi

if [ "$PROBLEM_COUNT" -gt 0 ]; then
    print_summary FAIL "preflight refused; nothing was built, deleted, tested or written"
    echo "gate-x64: FAILED" >&2
    exit 1
fi

if [ "$SOURCE_IS_MNT" = "1" ]; then
    mirror="$HOME/mirrors/kr"
    mirror_tool="$ROOT/scripts/kr-mirror.sh"
    echo "gate-x64: source is $ROOT; building from the ext4 mirror at $mirror" >&2
    if ! sh "$mirror_tool" --source "$ROOT" --wait 600 >&2; then
        fail "the ext4 mirror could not be refreshed; nothing was built or deleted"
    fi
    [ -f "$mirror/scripts/gate-x64.sh" ] || fail "the refreshed mirror at $mirror has no scripts/gate-x64.sh"
    git_dir="$(git -C "$ROOT" rev-parse --absolute-git-dir 2>/dev/null || true)"
    [ -n "$git_dir" ] || fail "cannot resolve the git directory of $ROOT"
    export GIT_DIR="$git_dir"
    export GIT_WORK_TREE="$ROOT"
    export KR_GATE_X64_SOURCE="$ROOT"
    exec bash "$mirror/scripts/gate-x64.sh" "${ORIGINAL_ARGS[@]}"
fi

if [ -z "$LOG_DIR" ]; then
    LOG_DIR="$ROOT/build/gate-x64/$(date -u +%Y%m%dT%H%M%SZ)"
else
    case "$LOG_DIR" in
        /*) ;;
        *) LOG_DIR="$ROOT/$LOG_DIR" ;;
    esac
fi
mkdir -p "$LOG_DIR" || fail "cannot create the log directory $LOG_DIR"
echo "gate-x64: revision $HEAD_FULL"
echo "gate-x64: build trees under $ROOT/build"
echo "gate-x64: logs $LOG_DIR"

# GCC 15 in this WSL image intermittently segfaults while collecting its own
# trees; the Linux rows run with an unlimited stack (migration.md §7.1a) and
# gate-linux.sh caps the build at eight jobs on x86_64.
ulimit -s unlimited 2>/dev/null || true

for preset in $PRESETS; do
    build_dir="$ROOT/build/$preset"
    case "$build_dir" in
        "$ROOT/build/linux-gcc-debug"|"$ROOT/build/linux-clang-debug"|"$ROOT/build/linux-sanitize"|"$ROOT/build/linux-gcc-release") ;;
        *) fail "refusing to delete '$build_dir': it is not one of the four Linux gate build trees" ;;
    esac
    if [ -e "$build_dir" ]; then
        if [ ! -d "$build_dir" ]; then
            fail "refusing to delete '$build_dir': it is not a directory"
        fi
        echo "gate-x64: deleting $build_dir"
        rm -rf -- "$build_dir" || fail "could not delete $build_dir"
    else
        echo "gate-x64: $build_dir absent (already clean)"
    fi
done

for preset in $PRESETS; do
    echo ""
    echo "== gate-x64 row $preset"
    if ! tip_unchanged; then
        abort_gate "$TIP_ERROR"
    fi
    row_log="$LOG_DIR/linux-$preset.log"
    bash scripts/gate-linux.sh --preset "$preset" --no-collect 2>&1 | tee "$row_log"
    code=$?
    rows="$(extract_rows "$row_log" "$preset")"
    expected="$(expected_total_for "$preset")"
    if [ "$code" -ne 0 ]; then
        ROW_STATUS["$preset"]="FAIL"
        [ -n "$rows" ] && ROW_COUNT["$preset"]="$rows/$expected"
        echo "gate-x64: row $preset FAILED (exit $code); log: $row_log" >&2
        tail -n 30 "$row_log" >&2
        echo "gate-x64-row $preset FAIL ${rows:-0}"
        abort_gate "row $preset failed (exit $code); see $row_log"
    fi
    if [ -z "$rows" ]; then
        ROW_STATUS["$preset"]="FAIL"
        echo "gate-x64: row $preset exited 0 but its row-count assertion was not observed in $row_log" >&2
        tail -n 10 "$row_log" >&2
        echo "gate-x64-row $preset FAIL 0"
        abort_gate "row $preset passed but its row-count assertion was not observed"
    fi
    if [ -n "$expected" ] && [ "$rows" != "$expected" ]; then
        ROW_STATUS["$preset"]="FAIL"
        ROW_COUNT["$preset"]="$rows/$expected"
        echo "gate-x64-row $preset FAIL $rows"
        abort_gate "row $preset asserted $rows rows but scripts/row-counts.tsv expects $expected"
    fi
    ROW_STATUS["$preset"]="PASS"
    ROW_COUNT["$preset"]="$rows/$expected"
    echo "gate-x64-row $preset PASS $rows"
    if ! tip_unchanged; then
        abort_gate "$TIP_ERROR"
    fi
done

if [ "$SKIP_CANONICAL" = "1" ]; then
    echo ""
    echo "gate-x64: canonical refresh skipped (--skip-canonical)"
    CANONICAL_STATUS="skipped (--skip-canonical)"
else
    if ! tip_unchanged; then
        abort_gate "$TIP_ERROR"
    fi
    echo ""
    echo "== gate-x64 canonical Linux collections"
    for config in Debug Release; do
        case "$config" in
            Debug) sub="linux-gcc-debug" ;;
            *) sub="linux-gcc-release" ;;
        esac
        log="$LOG_DIR/canonical-linux-$config.log"
        echo "gate-x64: refreshing the $config collection from build/$sub"
        if [ "$STOP_RUNNING" = "1" ]; then
            bash scripts/refresh-canonical-bins.sh --configuration "$config" --skip-build --build-dir "build/$sub" --revision "$HEAD_FULL" --stop-running 2>&1 | tee "$log"
        else
            bash scripts/refresh-canonical-bins.sh --configuration "$config" --skip-build --build-dir "build/$sub" --revision "$HEAD_FULL" 2>&1 | tee "$log"
        fi
        code=$?
        if [ "$code" -ne 0 ]; then
            CANONICAL_STATUS="FAIL"
            echo "gate-x64: canonical Linux $config refresh FAILED (exit $code); log: $log" >&2
            tail -n 30 "$log" >&2
            echo "gate-x64-canonical linux FAIL"
            abort_gate "canonical Linux $config refresh failed (exit $code); see $log"
        fi
    done
    check_log="$LOG_DIR/canonical-linux-check.log"
    echo "gate-x64: checking both Linux canonical collections"
    bash scripts/refresh-canonical-bins.sh --check --configuration Debug,Release --revision "$HEAD_FULL" 2>&1 | tee "$check_log"
    code=$?
    if [ "$code" -ne 0 ]; then
        CANONICAL_STATUS="FAIL"
        echo "gate-x64: canonical Linux check FAILED (exit $code); log: $check_log" >&2
        tail -n 30 "$check_log" >&2
        echo "gate-x64-canonical linux FAIL"
        abort_gate "canonical Linux check failed (exit $code); see $check_log"
    fi
    if [ "$ROOT" != "$SOURCE_ROOT" ]; then
        CANONICAL_STATUS="PASS (mirror bin, bin/debug at ${HEAD_FULL:0:7})"
    else
        CANONICAL_STATUS="PASS (bin, bin/debug at ${HEAD_FULL:0:7})"
    fi
    echo "gate-x64-canonical linux PASS"
fi

if ! tip_unchanged; then
    abort_gate "$TIP_ERROR"
fi

print_summary PASS ""
echo "gate-x64: PASS ($HEAD_FULL)"
exit 0
