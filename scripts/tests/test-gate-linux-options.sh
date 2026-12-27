#!/bin/sh
# Focused option-parsing test for scripts/gate-linux.sh (H-13).
#
#   sh scripts/tests/test-gate-linux-options.sh
#
# H-13: --in-place was recognised by the early /mnt-path scan but not by the
# main option loop, so the documented escape hatch always exited 2 with
# "unknown option". This test runs the real script with a fake cmake/ctest on
# PATH (configure/build only, no tests, no collection) and checks:
#   * --in-place is accepted and reaches configure and build;
#   * an unknown option is still refused with exit 2;
#   * the same invocation against a copy with the --in-place case removed exits
#     2, so the test really catches the H-13 regression.
#   * the imported krc/scripts/gate-linux.sh copy (the one H-13 cites, now kept
#     as a pre-merge historical copy) accepts --in-place as well and stops when
#     its doctor fails (T2/M-37).
#
# It writes nothing outside a temporary directory.
set -u

repo_root="$(cd "$(dirname "$0")/../.." && pwd)"
gate="$repo_root/scripts/gate-linux.sh"
[ -f "$gate" ] || { echo "test-gate-linux-options: cannot find $gate" >&2; exit 1; }

scratch="$(mktemp -d "${TMPDIR:-/tmp}/gate-linux-options.XXXXXX")"
cleanup() { rm -rf "$scratch"; }
trap cleanup EXIT HUP INT TERM

failures=""
fail() { failures="$failures
$*"; }

mkdir -p "$scratch/bin" "$scratch/fake-repo/scripts"
cp "$gate" "$scratch/fake-repo/scripts/gate-linux.sh"
chmod +x "$scratch/fake-repo/scripts/gate-linux.sh"

cat >"$scratch/bin/cmake" <<'SH'
#!/bin/sh
[ -n "${FAKE_CMAKE_LOG:-}" ] && printf '%s\n' "$*" >>"$FAKE_CMAKE_LOG"
exit 0
SH
chmod +x "$scratch/bin/cmake"

cat >"$scratch/bin/fake-doctor.sh" <<'SH'
#!/bin/sh
echo "doctor: ${1:-unknown} (fake)"
exit "${FAKE_DOCTOR_STATUS:-0}"
SH
chmod +x "$scratch/bin/fake-doctor.sh"
export KRC_DOCTOR_TOOL="$scratch/bin/fake-doctor.sh"

run_gate() { # <script> <args...> ; sets status and output
    FAKE_CMAKE_LOG="$scratch/cmake.log"
    : >"$FAKE_CMAKE_LOG"
    export FAKE_CMAKE_LOG
    if output="$(PATH="$scratch/bin:$PATH" bash "$@" 2>&1)"; then
        status=0
    else
        status=$?
    fi
}

gate_under_test="$scratch/fake-repo/scripts/gate-linux.sh"

# 1. The documented escape hatch must be accepted and reach configure/build.
run_gate "$gate_under_test" --in-place --skip-doctor --skip-tests --no-collect
[ "$status" = "0" ] || fail "expected --in-place to exit 0, got $status: $output"
case "$output" in
    *"unknown option"*) fail "--in-place was treated as an unknown option: $output" ;;
esac
grep -q '^--preset linux-gcc-debug' "$scratch/cmake.log" ||
    fail "--in-place did not reach configure: $(cat "$scratch/cmake.log")"
grep -q '^--build --preset linux-gcc-debug' "$scratch/cmake.log" ||
    fail "--in-place did not reach build: $(cat "$scratch/cmake.log")"
case "$output" in
    *"gate-linux: PASS"*) ;;
    *) fail "expected the gate to finish PASS, got: $output" ;;
esac

# 2. Unknown options are still rejected, with the usage exit code.
run_gate "$gate_under_test" --definitely-not-an-option
[ "$status" = "2" ] || fail "expected an unknown option to exit 2, got $status: $output"
case "$output" in
    *"unknown option '--definitely-not-an-option'"*) ;;
    *) fail "expected an unknown-option diagnostic, got: $output" ;;
esac

# 3. Simulate the H-13 parser (no --in-place case in the main loop) and check
#    that this test catches it. The pattern is the accepted option line.
grep -q '^        --in-place) ;;$' "$gate_under_test" ||
    fail "gate-linux.sh no longer has the --in-place option case this test checks"
sed '/^        --in-place) ;;$/d' "$gate_under_test" >"$scratch/fake-repo/scripts/gate-linux-prefix.sh"
run_gate "$scratch/fake-repo/scripts/gate-linux-prefix.sh" --in-place --skip-doctor --skip-tests --no-collect
[ "$status" = "2" ] ||
    fail "the simulated H-13 parser should have exited 2, got $status: $output"
case "$output" in
    *"unknown option '--in-place'"*) ;;
    *) fail "the simulated H-13 parser did not report --in-place as unknown: $output" ;;
esac

# 4. The imported pre-merge krc/scripts/gate-linux.sh copy has the same parser
#    shape the review cited. It must accept --in-place and reach configure/build.
krc_gate="$repo_root/krc/scripts/gate-linux.sh"
if [ -f "$krc_gate" ]; then
    mkdir -p "$scratch/fake-krc/scripts" "$scratch/fake-krc/sysroot" \
             "$scratch/fake-krc/build/linux-gcc-debug/stage/sysroot"
    cp "$krc_gate" "$scratch/fake-krc/scripts/gate-linux.sh"
    chmod +x "$scratch/fake-krc/scripts/gate-linux.sh"
    krc_gate_under_test="$scratch/fake-krc/scripts/gate-linux.sh"
    run_gate "$krc_gate_under_test" --in-place --preset linux-gcc-debug --skip-tests
    [ "$status" = "0" ] || fail "krc/scripts --in-place should exit 0, got $status: $output"
    case "$output" in
        *"unknown option"*) fail "krc/scripts --in-place was treated as an unknown option: $output" ;;
        *"GATE LINUX: PASS"*) ;;
        *) fail "krc/scripts gate did not finish PASS: $output" ;;
    esac
    grep -q '^--preset linux-gcc-debug' "$scratch/cmake.log" ||
        fail "krc/scripts --in-place did not reach configure: $(cat "$scratch/cmake.log")"
    grep -q '^--build --preset linux-gcc-debug' "$scratch/cmake.log" ||
        fail "krc/scripts --in-place did not reach build: $(cat "$scratch/cmake.log")"

    # A failing doctor must stop the gate rather than be reported and ignored.
    FAKE_DOCTOR_STATUS=1
    export FAKE_DOCTOR_STATUS
    run_gate "$krc_gate_under_test" --in-place --preset linux-gcc-debug --skip-tests
    [ "$status" = "1" ] || fail "krc/scripts should exit 1 when doctor fails, got $status: $output"
    case "$output" in
        *"doctor failed"*) ;;
        *) fail "krc/scripts did not report the failing doctor: $output" ;;
    esac
    unset FAKE_DOCTOR_STATUS

    # Simulate the pre-H-13 parser for this copy too.
    grep -q '^        --in-place) ;;$' "$krc_gate_under_test" ||
        fail "krc/scripts/gate-linux.sh no longer has the --in-place option case this test checks"
    sed '/^        --in-place) ;;$/d' "$krc_gate_under_test" >"$scratch/fake-krc/scripts/gate-linux-prefix.sh"
    run_gate "$scratch/fake-krc/scripts/gate-linux-prefix.sh" --in-place --preset linux-gcc-debug --skip-tests
    [ "$status" = "2" ] || fail "the simulated krc/scripts H-13 parser should have exited 2, got $status: $output"
else
    fail "krc/scripts/gate-linux.sh is missing; expected the imported pre-merge copy"
fi

if [ -n "$failures" ]; then
    printf 'test-gate-linux-options: FAIL%s\n' "$failures" >&2
    exit 1
fi
echo "test-gate-linux-options: PASS (6 scenarios)"
