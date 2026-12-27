#!/bin/sh
# Proves the Linux release archive is reproducible and self-contained.
#
#   sh scripts/verify-release.sh
#
# Builds the release twice from independent build directories under one build
# root (wiped in between; host binaries record the configure-time staged sysroot
# path), compares the two archives and their SHA256SUMS, removes the build tree,
# then unpacks one archive and exercises it alone: all three VMs print their
# surface-2 version, each hosts the debugger headlessly, and the packaged krc
# compiles and links a C guest with the packaged sysroot/runtime, which the
# packaged kr32 runs with the guest's exit status.
#
# The two builds configure KR_BIN_COLLECT=OFF (release.sh --build-dir), and the
# checkout's canonical bin/ collection (bin/ and its bin/debug subdirectory) is
# fingerprinted before the builds, after the builds and at the end; any change
# fails the run. The unpacked archive's installed text assets must be canonical
# LF (no CR bytes and a final LF; binary assets are skipped by extension and by
# content, because Linux host executables in bin/ have no file extension). The
# install folds source text and the pack folds generated CMake files, so a CR or
# a missing final LF means the payload depends on the checkout's EOL state or a
# normalizer was bypassed.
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

# Fingerprint of a canonical collection: every file under root/bin (including
# bin/debug, the sysroot and the .revision stamp) with its SHA-256, or an
# explicit absent marker. Used to prove the temporary builds and the unpacked
# verification leave the checkout's bin/ exactly as it was.
canonical_snapshot() {
    python3 - "$root" <<'PY'
import hashlib
import os
import sys

root = sys.argv[1]
base = os.path.join(root, 'bin')
if not os.path.isdir(base):
    print('absent:bin')
    sys.exit(0)
entries = []
for directory, directories, files in os.walk(base):
    directories.sort()
    for name in sorted(files):
        full = os.path.join(directory, name)
        rel = os.path.relpath(full, root).replace(os.sep, '/')
        digest = hashlib.sha256()
        with open(full, 'rb') as source:
            for chunk in iter(lambda: source.read(1 << 20), b''):
                digest.update(chunk)
        entries.append(f'{rel} {digest.hexdigest()}')
print('present:bin')
print('\n'.join(entries))
PY
}

canonical_count() {
    if [ "$1" = "absent:bin" ]; then
        printf '0'
    else
        printf '%s\n' "$1" | sed '1d' | grep -c . || true
    fi
}

# Prints the number of text assets checked after failing when any of them is
# not canonical LF. Binary assets are skipped by extension and by content (NUL
# byte or ELF/PE header): Linux host executables under bin/ have no extension.
assert_lf_text_assets() {
    python3 - "$1" <<'PY'
import os
import sys

root = sys.argv[1]
binary_extensions = {
    '.a', '.bin', '.dll', '.exe', '.gif', '.ico', '.jpg', '.kro', '.lib',
    '.o', '.obj', '.otf', '.pdb', '.png', '.ppm', '.so', '.ttc', '.ttf',
    '.wav', '.woff', '.woff2', '.zip',
}
bad = []
checked = 0
for directory, _, files in os.walk(root):
    for name in sorted(files):
        full = os.path.join(directory, name)
        rel = os.path.relpath(full, root).replace(os.sep, '/')
        with open(full, 'rb') as source:
            data = source.read()
        if os.path.splitext(rel)[1].lower() in binary_extensions:
            continue
        if b'\x00' in data or data.startswith(b'\x7fELF') or data.startswith(b'MZ'):
            continue
        checked += 1
        if b'\r' in data:
            bad.append(f'{rel} (CR byte)')
        elif data and not data.endswith(b'\n'):
            bad.append(f'{rel} (no final LF)')
if bad:
    sample = ', '.join(bad[:5])
    print(f'verify-release: {len(bad)} installed text asset(s) are not canonical LF: {sample}',
          file=sys.stderr)
    sys.exit(1)
print(checked)
PY
}

canonical_before="$(canonical_snapshot)"
for pass in first second; do
    rm -rf "$work/tree"
    mkdir -p "$work/$pass"
    if ! sh scripts/release.sh --version "$version" --platform "$platform" --preset "$preset" \
            --build-dir "$work/tree" --out-dir "$work/$pass" >"$work/release-$pass.log" 2>&1; then
        echo "verify-release: the $pass build failed; see $work/release-$pass.log" >&2
        tail -n 20 "$work/release-$pass.log" >&2
        exit 1
    fi
    rm -rf "$work/tree"
done

# Show the install-time and pack-time EOL fold counts for the record.
for pass in first second; do
    for key in 'Normalized installed text assets' 'release: folded'; do
        if line="$(grep "$key" "$work/release-$pass.log" | tail -n 1)" && [ -n "$line" ]; then
            echo "verify-release: $pass: $line"
        fi
    done
done

# The two builds are temporary (--build-dir, KR_BIN_COLLECT=OFF); canonical bin/
# must be exactly as it was before they started.
canonical_after_builds="$(canonical_snapshot)"
if [ "$canonical_after_builds" != "$canonical_before" ]; then
    echo "verify-release: the temporary Release builds changed canonical bin/ (before: $(canonical_count "$canonical_before") file(s), after: $(canonical_count "$canonical_after_builds") file(s)); temporary builds must configure KR_BIN_COLLECT=OFF and never collect into bin/" >&2
    exit 1
fi
if [ "$canonical_before" = "absent:bin" ]; then
    echo "verify-release: canonical bin/ absent before and after"
else
    echo "verify-release: canonical bin/ unchanged ($(canonical_count "$canonical_before") file(s))"
fi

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
if ! lf_count="$(assert_lf_text_assets "$archive_root")"; then
    exit 1
fi
echo "verify-release: installed text assets are LF ($lf_count file(s) checked)"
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
# The guest includes a sysroot header so --sysroot is exercised, not just
# accepted; the packaged tree cannot fall back to the build-time sysroot path.
printf '#include <stdint.h>\nint main(void) {\n    uint32_t answer = 42;\n    return (int)answer;\n}\n' > "$guest"
object="$work/hello.kro"
"$bin/krc" --sysroot "$sysroot" -c --target kr32 "$guest" -o "$object"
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

# The whole run, not only its builds, must leave the canonical collection alone.
canonical_end="$(canonical_snapshot)"
if [ "$canonical_end" != "$canonical_before" ]; then
    echo "verify-release: a verification step changed canonical bin/" >&2
    exit 1
fi
echo "verify-release: PASS"
