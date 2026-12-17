#!/bin/sh
# Proves the Linux release archive is reproducible and self-contained.
#
#   sh scripts/verify-release.sh
#
# Builds the release twice at one build root (wiped in between; host binaries
# record the configure-time staged sysroot path), compares the two archives and
# their SHA256SUMS, removes the build tree, then unpacks one archive and exercises
# it alone: all three VMs print their surface-2 version, and the packaged krc
# compiles and links a C guest with the packaged sysroot/runtime, which the
# packaged kr32 runs with the guest's exit status.
set -eu

root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

platform="linux-x64"
preset="linux-gcc-release"
work="build/release-verify"
rm -rf "$work"
mkdir -p "$work"

version="$(sed -n 's/^project(kr VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt | head -1)"
[ -n "$version" ] || { echo "verify-release: cannot read the root project version" >&2; exit 1; }

for pass in first second; do
    rm -rf "build/$preset"
    sh scripts/release.sh --version "$version" --platform "$platform" --preset "$preset" >/dev/null
    mkdir -p "$work/$pass"
    cp build/releases/kr-"$version"-"$platform".zip "$work/$pass/"
    cp build/releases/SHA256SUMS "$work/$pass/"
    rm -rf "build/$preset"
done

zip_name="kr-$version-$platform.zip"
first_hash="$(sha256sum "$work/first/$zip_name" | cut -d' ' -f1)"
second_hash="$(sha256sum "$work/second/$zip_name" | cut -d' ' -f1)"
if [ "$first_hash" != "$second_hash" ]; then
    echo "verify-release: the two archives differ ($first_hash vs $second_hash)" >&2
    exit 1
fi
if ! cmp -s "$work/first/SHA256SUMS" "$work/second/SHA256SUMS"; then
    echo "verify-release: the two SHA256SUMS differ" >&2
    exit 1
fi
echo "verify-release: two builds are byte-identical ($first_hash)"

unpack="$work/unpack"
python3 - "$work/first/$zip_name" "$unpack" <<'PY'
import sys
import zipfile
with zipfile.ZipFile(sys.argv[1]) as archive:
    archive.extractall(sys.argv[2])
PY
archive_root="$unpack/kr-$version-$platform"
# Python's zipfile does not restore Unix mode bits on extraction; the zip records
# them (see release.sh), so apply the executable bit here.
chmod +x "$unpack/kr-$version-$platform/bin/"* 2>/dev/null || true
bin="$archive_root/bin"
sysroot="$archive_root/share/krc/sysroot"

for vm in kr32 kr216 kr232; do
    output="$("$bin/$vm" --version)"
    if ! printf '%s' "$output" | grep -q 'krvm surface 2'; then
        echo "verify-release: $vm --version failed: $output" >&2
        exit 1
    fi
    echo "verify-release: $vm says $(printf '%s' "$output" | head -1)"
done

# The debugger is inside every shipped VM: the headless host must open, render and
# exit from the unpacked archive alone.
for vm in kr32 kr216 kr232; do
    debug="$("$bin/$vm" dbg --headless --frames 1)"
    if ! printf '%s' "$debug" | grep -q 'frame hash'; then
        echo "verify-release: $vm dbg --headless failed: $debug" >&2
        exit 1
    fi
    echo "verify-release: $vm hosts the debugger ($(printf '%s' "$debug" | head -1))"
done

guest="$work/hello.c"
printf 'int main(void) {\n    return 42;\n}\n' > "$guest"
object="$work/hello.kro"
"$bin/krc" -c --target kr32 "$guest" -o "$object"
# kr32's -c does not take assembly input; `krc image` assembles sources directly.
# libkrcrt.kro's getchar reads the DISPLAY line editor, so display.kro and its
# trampoline travel with it, exactly as the README recipe and LinkRuntime link them.
objects="$object $sysroot/kr32/lib/libkrcrt.kro $sysroot/kr32/lib/display.kro $sysroot/kr32/lib/display_call.s"
for runtime in crt0.s fileio.s eh.s; do
    objects="$objects $sysroot/kr32/lib/$runtime"
done
image="$work/hello.kr32"
# shellcheck disable=SC2086
"$bin/krc" image --target=kr32 --entry=_start $objects -o "$image"

status=0
"$bin/kr32" vm "$image" --display null --max-steps 100000 >/dev/null 2>&1 || status=$?
if [ "$status" != "42" ]; then
    echo "verify-release: the packaged kr32 ran the guest with status $status" >&2
    exit 1
fi
echo "verify-release: packed tools compiled, linked and ran a guest (exit 42)"
echo "verify-release: PASS"
