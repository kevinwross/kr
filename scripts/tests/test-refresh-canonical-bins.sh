#!/bin/sh
# Focused test for scripts/refresh-canonical-bins.sh (the Linux companion).
#
#   sh scripts/tests/test-refresh-canonical-bins.sh
#
# Builds a fake canonical collection from fake build trees - a tiny C program
# that reports a version/revision and can hold itself alive - and exercises:
#   * a refresh writes the collection, the sysroot and the .revision stamp;
#   * --check passes on the fresh collection and fails on a tampered file;
#   * --check fails on a stale revision and passes with --allow-stale-revision;
#   * a collection executable held by a running process makes a refresh fail
#     with the process name and PID, and leaves the previous set byte-identical;
#   * --stop-running stops exactly that process and refreshes the set.
#
# It runs entirely under a temporary directory (the fake build tree follows the
# Ninja single-config layout: <build>/krc/host/bin/krc and
# <build>/vm/<vm>/<vm>). KEEP=1 keeps the scratch tree and the holder process.
set -u

repo_root="$(cd "$(dirname "$0")/../.." && pwd)"
script="$repo_root/scripts/refresh-canonical-bins.sh"
[ -f "$script" ] || { echo "test-refresh-canonical-bins: cannot find $script" >&2; exit 1; }
for tool in cc sha256sum git; do
    command -v "$tool" >/dev/null 2>&1 ||
        { echo "test-refresh-canonical-bins: $tool was not found on PATH" >&2; exit 1; }
done

scratch="$(mktemp -d "${TMPDIR:-/tmp}/refresh-canonical-test.XXXXXX")"
keep="${KEEP:-0}"
holder_pid=""

cleanup() {
    if [ -n "$holder_pid" ] && kill -0 "$holder_pid" 2>/dev/null; then
        kill -TERM "$holder_pid" 2>/dev/null || true
    fi
    if [ "$keep" = "1" ]; then
        echo "test-refresh-canonical-bins: kept $scratch" >&2
    else
        rm -rf "$scratch"
    fi
}
trap cleanup EXIT HUP INT TERM

failures=""
fail() {
    failures="$failures
$*"
}
summary() {
    if [ -n "$failures" ]; then
        printf 'test-refresh-canonical-bins: FAIL%s\n' "$failures" >&2
        exit 1
    fi
    echo "test-refresh-canonical-bins: PASS (8 scenarios)"
    exit 0
}

output=""
status=0
run_refresher() {
    if output="$(sh "$script" --in-place "$@" 2>&1)"; then
        status=0
    else
        status=$?
    fi
}

assert_status() {
    [ "$status" = "$1" ] || fail "expected exit $1, got $status: $output"
}
assert_contains() {
    case "$output" in
        *"$1"*) ;;
        *) fail "expected '$1' in the output: $output" ;;
    esac
}

file_hashes() { # collection -> "name=hash" lines
    for name in krc krld kr32 kr216 kr232; do
        printf '%s=%s\n' "$name" "$(sha256sum "$1/$name" | cut -d' ' -f1)"
    done
}

file_locked() { # 0 = locked, 1 = not locked
    [ -e "$1" ] || return 1
    if ( : >>"$1" ) 2>/dev/null; then
        return 1
    fi
    return 0
}

# ---- the fake executable -----------------------------------------------------
cat >"$scratch/fake.c" <<'C'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv) {
    const char *revision = getenv("FAKE_REV");
    const char *configuration = getenv("FAKE_CONFIG");
    if (argc > 1 && strcmp(argv[1], "--hold") == 0) {
        sleep(60);
        return 0;
    }
    printf("krc 0.2.0\n");
    printf("build %s, revision %s, fake\n",
           configuration ? configuration : "Debug",
           revision ? revision : "aaaaaaa");
    return 0;
}
C
cc -O0 -o "$scratch/fake" "$scratch/fake.c" ||
    { echo "test-refresh-canonical-bins: cc failed to build the fake executable" >&2; exit 1; }

new_fake_build_tree() { # build_root sysroot_text
    build_root="$1"
    sysroot="$build_root/krc/stage/sysroot"
    mkdir -p "$build_root/krc/host/bin" "$sysroot/include" "$sysroot/kr32/lib"
    cp "$scratch/fake" "$build_root/krc/host/bin/krc"
    cp "$scratch/fake" "$build_root/krc/host/bin/krld"
    for vm in kr32 kr216 kr232; do
        mkdir -p "$build_root/vm/$vm"
        cp "$scratch/fake" "$build_root/vm/$vm/$vm"
    done
    printf '%s\n' "$2" >"$sysroot/include/stdio.h"
    printf '%s\n' "$2" >"$sysroot/kr32/lib/libkrcrt.kro"
}

build_a="$scratch/build-a"
build_b="$scratch/build-b"
new_fake_build_tree "$build_a" "fake sysroot A"
new_fake_build_tree "$build_b" "fake sysroot B"

bin_dir="$scratch/bin"
collection="$bin_dir/debug"
revision_a="aaaaaaa"
revision_b="bbbbbbb"
export FAKE_CONFIG="Debug"

# 1. --check on a collection that does not exist yet.
run_refresher --check --revision "$revision_a" --bin-dir "$bin_dir"
assert_status 1
assert_contains "does not exist"

# 2. Refresh the Debug collection from the fake build tree.
export FAKE_REV="$revision_a"
run_refresher --configuration Debug --skip-build --build-dir "$build_a" \
    --revision "$revision_a" --bin-dir "$bin_dir"
assert_status 0
for name in krc krld kr32 kr216 kr232; do
    [ -f "$collection/$name" ] || fail "the refresh did not write $name"
done
[ -f "$collection/.revision" ] || fail "the refresh did not write the .revision stamp"
grep -q "^revision=$revision_a$" "$collection/.revision" ||
    fail "the stamp does not record the built revision"
grep -q "^configuration=Debug$" "$collection/.revision" ||
    fail "the stamp does not record the configuration"
[ -f "$collection/share/krc/sysroot/include/stdio.h" ] ||
    fail "the refresh did not stage the sysroot"
grep -q "fake sysroot A" "$collection/share/krc/sysroot/include/stdio.h" ||
    fail "the staged sysroot is not the built one"

# 3. --check on the fresh collection.
run_refresher --check --revision "$revision_a" --bin-dir "$bin_dir"
assert_status 0
assert_contains "PASS"

# 4. --check catches a changed executable.
printf 'tampered\n' >>"$collection/kr216"
run_refresher --check --revision "$revision_a" --bin-dir "$bin_dir"
assert_status 1
assert_contains "does not match its stamp"

# 5. --check catches a stale revision unless --allow-stale-revision is given.
export FAKE_REV="$revision_a"
run_refresher --configuration Debug --skip-build --build-dir "$build_a" \
    --revision "$revision_a" --bin-dir "$bin_dir"
assert_status 0
run_refresher --check --revision "$revision_b" --bin-dir "$bin_dir"
assert_status 1
assert_contains "run a refresh"
run_refresher --check --revision "$revision_b" --allow-stale-revision --bin-dir "$bin_dir"
assert_status 0
assert_contains "WARNING"

# 6. A running collection executable blocks a refresh, names its PID, and
#    leaves the previous set byte-identical.
"$collection/kr32" --hold &
holder_pid=$!
elapsed=0
while ! file_locked "$collection/kr32" && [ "$elapsed" -lt 10 ]; do
    sleep 1
    elapsed=$((elapsed + 1))
done
file_locked "$collection/kr32" || fail "the fake holder did not keep its executable busy"
before="$(file_hashes "$collection")"
export FAKE_REV="$revision_b"
run_refresher --configuration Debug --skip-build --build-dir "$build_b" \
    --revision "$revision_b" --bin-dir "$bin_dir"
assert_status 1
assert_contains "canonical collection is in use"
assert_contains "PID $holder_pid"
after="$(file_hashes "$collection")"
[ "$before" = "$after" ] || fail "the failed refresh replaced a collection executable (partial replacement)"

# 7. --stop-running stops only the canonical executable and refreshes the set.
run_refresher --configuration Debug --skip-build --build-dir "$build_b" \
    --revision "$revision_b" --bin-dir "$bin_dir" --stop-running
assert_status 0
sleep 1
kill -0 "$holder_pid" 2>/dev/null && fail "--stop-running did not stop the holder"
holder_pid=""
grep -q "^revision=$revision_b$" "$collection/.revision" ||
    fail "the refresh after stopping did not record the new revision"
grep -q "fake sysroot B" "$collection/share/krc/sysroot/include/stdio.h" ||
    fail "the refreshed sysroot is not the new one"
run_refresher --check --revision "$revision_b" --bin-dir "$bin_dir"
assert_status 0

# 8. --check reports a missing stamp rather than passing silently.
mv "$collection/.revision" "$collection/.revision.missing"
run_refresher --check --revision "$revision_b" --bin-dir "$bin_dir"
assert_status 1
assert_contains "no revision stamp"

summary
