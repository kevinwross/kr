#!/bin/sh
# Builds the merged tree's Linux release archive: one deterministic zip, its
# SHA256SUMS, and the install tree they were made from.
#
#   sh scripts/release.sh [--version V] [--platform TAG] [--preset P]
#
# The zip is deterministic: entries are sorted and every timestamp is fixed, so
# two builds of the same source produce the same bytes. Archives are build output
# and are never committed (Q13). Run from the ext4 mirror, not /mnt/c.
set -eu

root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

version=""
platform="linux-x64"
preset="linux-gcc-release"
while [ $# -gt 0 ]; do
    case "$1" in
        --version) shift; version="${1:-}";;
        --version=*) version="${1#--version=}";;
        --platform) shift; platform="${1:-}";;
        --platform=*) platform="${1#--platform=}";;
        --preset) shift; preset="${1:-}";;
        --preset=*) preset="${1#--preset=}";;
        *) echo "release: unknown option '$1'" >&2; exit 2;;
    esac
    shift
done

if [ -z "$version" ]; then
    version="$(sed -n 's/^project(kr VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt | head -1)"
fi
[ -n "$version" ] || { echo "release: cannot read the root project version" >&2; exit 1; }

cmake --preset "$preset"
cmake --build --preset "$preset" -- -j 8

stage_root="build/release-stage"
prefix="$stage_root/prefix-$platform"
rm -rf "$prefix"
cmake --install "build/$preset" --prefix "$prefix"

archive_dir="kr-$version-$platform"
stage="$stage_root/$archive_dir"
rm -rf "$stage"
mkdir -p "$stage"
cp -a "$prefix/." "$stage/"

mkdir -p build/releases
zip_path="build/releases/$archive_dir.zip"
rm -f "$zip_path"
python3 - "$stage" "$archive_dir" "$zip_path" <<'PY'
import os
import sys
import zipfile

stage, archive_dir, zip_path = sys.argv[1], sys.argv[2], sys.argv[3]
fixed = (2000, 1, 1, 0, 0, 0)
entries = []
for directory, _, files in os.walk(stage):
    for name in files:
        full = os.path.join(directory, name)
        relative = os.path.relpath(full, stage).replace(os.sep, '/')
        entries.append((relative, full))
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
hash="$(sha256sum "build/releases/$name" | cut -d' ' -f1)"
printf '%s  %s\n' "$hash" "$name" > build/releases/SHA256SUMS
echo "release: build/releases/$name"
echo "release: build/releases/SHA256SUMS"
echo "release: sha256 $hash"
