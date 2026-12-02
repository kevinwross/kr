#!/bin/sh
# Reports the tools the merged tree's gates need. Exits non-zero when a required
# tool is missing, so a broken host says so before a build fails halfway.
#
#   scripts/doctor.sh
set -u

missing=0
report() {
    name="$1"; shift
    if command -v "$1" >/dev/null 2>&1; then
        version="$("$@" 2>&1 | head -1)"
        printf '%-14s %s\n' "$name" "$version"
    else
        printf '%-14s MISSING\n' "$name"
        missing=1
    fi
}

echo "== linux gate tools"
report cmake cmake --version
report ctest ctest --version
report ninja ninja --version
report git git --version
report node node --version
report g++ g++ --version
report clang++ clang++ --version
if command -v pkg-config >/dev/null 2>&1; then
    if pkg-config --exists sdl2; then
        printf '%-14s %s\n' "SDL2" "$(pkg-config --modversion sdl2)"
    else
        printf '%-14s MISSING (pkg-config sdl2)\n' "SDL2"
        missing=1
    fi
else
    printf '%-14s MISSING (pkg-config)\n' "SDL2"
    missing=1
fi
if [ -d "$HOME/mirrors" ]; then
    printf '%-14s %s\n' "mirror root" "$HOME/mirrors"
else
    printf '%-14s absent (kr-mirror.sh creates it)\n' "mirror root"
fi

if [ "$missing" != "0" ]; then
    echo "doctor: at least one required tool is missing" >&2
    exit 1
fi
echo "doctor: PASS"
