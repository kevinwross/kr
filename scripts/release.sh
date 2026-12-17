#!/bin/sh
# Builds the merged tree's Linux release archive: one deterministic zip, its
# SHA256SUMS, and the install tree they were made from.
#
#   sh scripts/release.sh [--version V] [--platform TAG] [--preset P]
#                         [--build-dir DIR] [--out-dir DIR]
#
# The zip is deterministic: entries are sorted and every timestamp is fixed, so
# two builds of the same source produce the same bytes. The install folds the
# installed source text (headers, sysroot sources, presenter text and docs) to
# LF, and the pack folds the generated CMake package files and any remaining
# text to canonical LF (LF line endings, final LF), so every text entry in the
# archive is canonical and the archive bytes do not depend on whether the
# checkout carries CRLF or LF text. Archives are build output and are never
# committed (Q13). Run from the ext4 mirror, not /mnt/c.
#
# --build-dir configures and builds DIR directly with the preset's generator,
# compiler and build type, plus KR_BIN_COLLECT=OFF: a temporary build (such as
# verify-release's two passes) must never copy its executables or sysroot into
# the checkout's canonical bin/ collections. Without it the preset's normal
# kr_bin target fills the collection. --out-dir is where the archive and
# SHA256SUMS are written (default build/releases).
set -eu

root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

version=""
platform="linux-x64"
preset="linux-gcc-release"
build_dir=""
out_dir="build/releases"
while [ $# -gt 0 ]; do
    case "$1" in
        --version) shift; version="${1:-}";;
        --version=*) version="${1#--version=}";;
        --platform) shift; platform="${1:-}";;
        --platform=*) platform="${1#--platform=}";;
        --preset) shift; preset="${1:-}";;
        --preset=*) preset="${1#--preset=}";;
        --build-dir) shift; build_dir="${1:-}";;
        --build-dir=*) build_dir="${1#--build-dir=}";;
        --out-dir) shift; out_dir="${1:-}";;
        --out-dir=*) out_dir="${1#--out-dir=}";;
        *) echo "release: unknown option '$1'" >&2; exit 2;;
    esac
    shift
done

if [ -z "$version" ]; then
    version="$(sed -n 's/^project(kr VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt | head -1)"
fi
[ -n "$version" ] || { echo "release: cannot read the root project version" >&2; exit 1; }

case "$out_dir" in
    /*) ;;
    *) out_dir="$root/$out_dir" ;;
esac

if [ -n "$build_dir" ]; then
    case "$build_dir" in
        /*) ;;
        *) build_dir="$root/$build_dir" ;;
    esac
    # A temporary build root (verify-release builds two of them) must not touch
    # the checkout's canonical collections: the root kr_bin target is what fills
    # <repo>/bin and <repo>/bin/debug, and it is part of ALL unless
    # KR_BIN_COLLECT is off. The gate's normal preset builds keep the default.
    cmake --preset "$preset" -B "$build_dir" -DKR_BIN_COLLECT=OFF
    cmake --build "$build_dir" -- -j 8
else
    cmake --preset "$preset"
    cmake --build --preset "$preset" -- -j 8
fi

stage_root="build/release-stage"
prefix="$stage_root/prefix-$platform"
rm -rf "$prefix"
install_dir="${build_dir:-$root/build/$preset}"
cmake --install "$install_dir" --prefix "$prefix"

archive_dir="kr-$version-$platform"
stage="$stage_root/$archive_dir"
rm -rf "$stage"
mkdir -p "$stage"
cp -a "$prefix/." "$stage/"

mkdir -p "$out_dir"
zip_path="$out_dir/$archive_dir.zip"
rm -f "$zip_path"
python3 - "$stage" "$archive_dir" "$zip_path" <<'PY'
import os
import sys
import zipfile

stage, archive_dir, zip_path = sys.argv[1], sys.argv[2], sys.argv[3]
fixed = (2000, 1, 1, 0, 0, 0)

# Binary assets are never folded. Linux's host executables (`bin/krc`, `bin/kr32`,
# ...) have no file extension, so the extension list alone is not enough: a file
# carrying a NUL byte or an ELF/PE header is binary too. Every other file is text
# and is written in canonical form: LF line endings and a final LF.
binary_extensions = {
    '.a', '.bin', '.dll', '.exe', '.gif', '.ico', '.jpg', '.kro', '.lib',
    '.o', '.obj', '.otf', '.pdb', '.png', '.ppm', '.so', '.ttc', '.ttf',
    '.wav', '.woff', '.woff2', '.zip',
}


def is_binary(relative, data):
    if os.path.splitext(relative)[1].lower() in binary_extensions:
        return True
    return b'\x00' in data or data.startswith(b'\x7fELF') or data.startswith(b'MZ')


folded = 0
checked = 0
entries = []
for directory, _, files in os.walk(stage):
    for name in files:
        full = os.path.join(directory, name)
        relative = os.path.relpath(full, stage).replace(os.sep, '/')
        entries.append((relative, full))
        with open(full, 'rb') as source:
            data = source.read()
        if is_binary(relative, data):
            continue
        checked += 1
        has_cr = b'\r' in data
        needs_final_lf = len(data) > 0 and not data.endswith(b'\n')
        if not has_cr and not needs_final_lf:
            continue
        text = data.replace(b'\r\n', b'\n').replace(b'\r', b'\n')
        if text and not text.endswith(b'\n'):
            text += b'\n'
        with open(full, 'wb') as target:
            target.write(text)
        folded += 1
if folded > 0:
    print(f"release: folded {folded} text file(s) to LF ({checked} text files checked)")

entries.sort()
with zipfile.ZipFile(zip_path, 'w', zipfile.ZIP_DEFLATED) as archive:
    for relative, full in entries:
        info = zipfile.ZipInfo(f"{archive_dir}/{relative}", date_time=fixed)
        info.compress_type = zipfile.ZIP_DEFLATED
        mode = 0o755 if os.access(full, os.X_OK) else 0o644
        info.external_attr = mode << 16
        with open(full, 'rb') as source:
            archive.writestr(info, source.read())
print(f"release: packed {len(entries)} file(s)")
PY

name="$archive_dir.zip"
hash="$(sha256sum "$out_dir/$name" | cut -d' ' -f1)"
printf '%s  %s\n' "$hash" "$name" > "$out_dir/SHA256SUMS"
echo "release: $out_dir/$name"
echo "release: $out_dir/SHA256SUMS"
echo "release: sha256 $hash"
