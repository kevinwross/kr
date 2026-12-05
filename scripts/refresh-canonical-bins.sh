#!/bin/sh
# Builds, collects and verifies the canonical bin collections under
# <repo>/bin (Release) and <repo>/bin/debug (Debug), including when one of the
# current executables is running from the collection.
#
#   sh scripts/refresh-canonical-bins.sh [--configuration Debug|Release|Debug,Release]
#        [--preset P] [--build-dir D] [--skip-build] [--check]
#        [--stop-running] [--allow-stale-revision] [--revision REV]
#        [--bin-dir D] [--stop-timeout N] [--in-place]
#
# The Windows twin is scripts/refresh-canonical-bins.ps1; both write the same
# `.revision` stamp and both verify it the same way. This script configures and
# builds with KR_BIN_COLLECT=OFF in a build directory it owns, stages the whole
# set beside the collection, detects running processes whose image is one of the
# collection executables, and swaps the set in with a backup/rollback. Without
# --stop-running a collection in use is reported with the owning process name and
# PID and nothing is replaced; --stop-running stops only those processes.
#
# A collection carries `.revision`: the git revision, configuration, compiler
# version, platform and the SHA-256 of every executable and of the sysroot
# manifest. --check re-verifies all of it and fails when the stamp names a
# revision other than the tree's HEAD; --allow-stale-revision verifies integrity
# only. Exit codes: 0 success, 1 failure; a failure never leaves a partially
# replaced collection.
#
# Linux builds run from the ext4 mirror, never from /mnt/c (the mount carries
# host paths in its debug data). Started from a /mnt path, this script refreshes
# ~/mirrors/kr through scripts/kr-mirror.sh and re-executes itself there;
# --in-place opts out for a deliberate mount build or a --check of a scratch
# collection.
set -u

root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root" || exit 1

in_place=0
for argument in "$@"; do
    if [ "$argument" = "--in-place" ]; then in_place=1; fi
done
case "$root" in
    /mnt/*)
        if [ "$in_place" = "1" ]; then
            echo "refresh-canonical: running on $root (--in-place): debug paths will carry the mount" >&2
        else
            mirror_tool="${KR_MIRROR_TOOL:-$root/scripts/kr-mirror.sh}"
            if [ ! -f "$mirror_tool" ]; then
                echo "refresh-canonical: $root is a /mnt path and no mirror tool was found at '$mirror_tool'; set KR_MIRROR_TOOL or pass --in-place" >&2
                exit 2
            fi
            sh "$mirror_tool" --wait 600 >&2
            mirror="$HOME/mirrors/kr"
            echo "refresh-canonical: source was $root; building from the mirror at $mirror" >&2
            exec bash "$mirror/scripts/refresh-canonical-bins.sh" "$@"
        fi
        ;;
esac

configurations="Debug"
preset=""
build_dir=""
skip_build=0
check=0
stop_running=0
allow_stale=0
revision=""
bin_dir=""
stop_timeout=10

while [ $# -gt 0 ]; do
    case "$1" in
        --configuration) shift; configurations="${1:-}";;
        --configuration=*) configurations="${1#--configuration=}";;
        --preset) shift; preset="${1:-}";;
        --preset=*) preset="${1#--preset=}";;
        --build-dir) shift; build_dir="${1:-}";;
        --build-dir=*) build_dir="${1#--build-dir=}";;
        --skip-build) skip_build=1;;
        --check) check=1;;
        --stop-running) stop_running=1;;
        --allow-stale-revision) allow_stale=1;;
        --revision) shift; revision="${1:-}";;
        --revision=*) revision="${1#--revision=}";;
        --bin-dir) shift; bin_dir="${1:-}";;
        --bin-dir=*) bin_dir="${1#--bin-dir=}";;
        --stop-timeout) shift; stop_timeout="${1:-10}";;
        --stop-timeout=*) stop_timeout="${1#--stop-timeout=}";;
        --in-place) ;;
        -h|--help)
            sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'
            exit 0;;
        *) echo "refresh-canonical: unknown option '$1'" >&2; exit 2;;
    esac
    shift
done

[ -n "$configurations" ] || { echo "refresh-canonical: no configuration requested" >&2; exit 1; }
[ -n "$bin_dir" ] || bin_dir="$root/bin"
case "$bin_dir" in
    /*) ;;
    *) bin_dir="$root/$bin_dir";;
esac

failure() {
    echo "refresh-canonical: $*" >&2
    exit 1
}

if [ "$check" = "1" ] && [ "$stop_running" = "1" ]; then
    failure "--check does not replace anything; --stop-running is only for a refresh"
fi
case "$configurations" in
    *,*)
        if [ -n "$preset" ]; then
            failure "--preset names one configuration; pass a single --configuration or drop --preset"
        fi
        if [ -n "$build_dir" ]; then
            failure "--build-dir holds one configuration; pass a single --configuration or drop --build-dir"
        fi
        ;;
esac

exe_names="krc krld kr32 kr216 kr232"
managed="krc krld kr32 kr216 kr232 share/krc/sysroot .revision"

if [ -z "$revision" ]; then
    revision="$(git -C "$root" rev-parse HEAD 2>/dev/null || true)"
    [ -n "$revision" ] || failure "cannot read the git revision of $root; pass --revision or run from a checkout"
fi

for tool in cmake git sha256sum; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        failure "$tool was not found on PATH"
    fi
done

collection_dir() { # configuration
    if [ "$1" = "Debug" ]; then
        printf '%s\n' "$bin_dir/debug"
    else
        printf '%s\n' "$bin_dir"
    fi
}

default_preset() { # configuration
    printf 'linux-gcc-%s\n' "$(printf '%s' "$1" | tr 'A-Z' 'a-z')"
}

default_build_dir() { # preset
    printf '%s\n' "$root/build/refresh-canonical/$1"
}

sha256_file() {
    sha256sum "$1" | cut -d' ' -f1
}

sysroot_manifest() { # dir -> "<hash> <count>"
    count="$(find "$1" -type f | wc -l | tr -d ' ')"
    hash="$(
        cd "$1" || exit 1
        find . -type f -print0 | LC_ALL=C sort -z |
            xargs -0 -r sha256sum | sed 's|^\([0-9a-f]*\)  \./|\1  |' |
            sha256sum | cut -d' ' -f1
    )"
    printf '%s %s\n' "$hash" "$count"
}

file_locked() { # 0 = locked, 1 = not locked (the file itself is never written)
    [ -e "$1" ] || return 1
    if ( : >>"$1" ) 2>/dev/null; then
        return 1
    fi
    return 0
}

processes_using_file() { # path -> "<pid> <name>" lines
    target="$(readlink -f "$1" 2>/dev/null || printf '%s' "$1")"
    for exe_link in /proc/[0-9]*/exe; do
        [ -e "$exe_link" ] || continue
        image="$(readlink "$exe_link" 2>/dev/null || true)"
        [ -n "$image" ] || continue
        image="${image% (deleted)}"
        if [ "$image" = "$target" ]; then
            process_id="${exe_link#/proc/}"
            process_id="${process_id%/exe}"
            process_name="$(cat "/proc/$process_id/comm" 2>/dev/null || printf 'unknown')"
            printf '%s %s\n' "$process_id" "$process_name"
        fi
    done
}

lock_report() { # prints one line per collection executable in use
    for name in $exe_names; do
        target="$(collection_dir "$1")/$name"
        owners="$(processes_using_file "$target")"
        if [ -n "$owners" ]; then
            while read -r process_id process_name; do
                [ -n "$process_id" ] || continue
                printf '  %s held by %s (PID %s)\n' "$target" "$process_name" "$process_id"
            done <<EOF
$owners
EOF
        elif file_locked "$target"; then
            printf '  %s held by a process that does not identify itself\n' "$target"
        fi
    done
}

assert_collection_unlocked() { # configuration [preflight]
    report="$(lock_report "$1")"
    [ -n "$report" ] || return 0
    if [ "$stop_running" = "0" ]; then
        printf 'refresh-canonical: the canonical collection is in use:\n%s\nclose the process(es) or pass --stop-running to stop only the canonical executables\n' "$report" >&2
        exit 1
    fi
    # A preflight run with --stop-running defers the stopping until after the
    # build, so the executables are not killed minutes before they are replaced.
    if [ "${2:-0}" = "1" ]; then
        return 0
    fi
    for name in $exe_names; do
        target="$(collection_dir "$1")/$name"
        owners="$(processes_using_file "$target")"
        [ -n "$owners" ] || continue
        while read -r process_id process_name; do
            [ -n "$process_id" ] || continue
            echo "refresh-canonical: stopping $process_name (PID $process_id) running $target"
            kill -TERM "$process_id" 2>/dev/null || kill -KILL "$process_id" 2>/dev/null || true
        done <<EOF
$owners
EOF
    done
    elapsed=0
    while [ -n "$(lock_report "$1")" ]; do
        if [ "$elapsed" -ge "$stop_timeout" ]; then
            failure "the canonical executables are still in use after stopping them:$(printf '\n%s' "$(lock_report "$1")")"
        fi
        sleep 1
        elapsed=$((elapsed + 1))
    done
}

resolve_build_executable() { # build_root configuration name
    case "$3" in
        krc|krld) base="$1/krc/host/bin";;
        *) base="$1/vm/$3";;
    esac
    if [ -f "$base/$2/$3" ]; then
        printf '%s\n' "$base/$2/$3"
    elif [ -f "$base/$3" ]; then
        printf '%s\n' "$base/$3"
    else
        failure "cannot find $3 under $base (looked in $base/$2 and $base); build the tree or pass a --build-dir that holds the artifacts"
    fi
}

resolve_build_sysroot() { # build_root
    cache="$1/CMakeCache.txt"
    if [ -f "$cache" ]; then
        from_cache="$(sed -n 's/^KRC_SYSROOT:PATH=//p' "$cache" | head -1)"
        if [ -n "$from_cache" ] && [ -d "$from_cache" ]; then
            printf '%s\n' "$from_cache"
            return 0
        fi
    fi
    if [ -d "$1/krc/stage/sysroot" ]; then
        printf '%s\n' "$1/krc/stage/sysroot"
        return 0
    fi
    failure "cannot find the staged sysroot under $1; build the tree first"
}

build_configuration() { # preset build_root configuration
    echo "refresh-canonical: configuring $1 in $2 (KR_BIN_COLLECT=OFF)"
    cmake --preset "$1" -B "$2" -DKR_BIN_COLLECT=OFF ||
        failure "configure failed for preset $1"
    echo "refresh-canonical: building the canonical targets for $3"
    cmake --build "$2" --config "$3" --target \
        krc krld kr32 kr216 kr232 \
        krc_stage_sysroot \
        krc_target_runtime_kr32 krc_target_runtime_kr232 krc_target_runtime_kr216 ||
        failure "build failed for preset $1 ($3)"
}

revision_matches() { # expected reported
    expected="$(printf '%s' "$1" | tr 'A-F' 'a-f')"
    reported="$(printf '%s' "$2" | tr 'A-F' 'a-f')"
    case "$expected" in "$reported"*) return 0;; esac
    case "$reported" in "$expected"*) return 0;; esac
    return 1
}

stamp_value() { # stamp key
    sed -n "s/^$2=//p" "$1" | head -1
}

check_collection() { # configuration
    config="$1"
    collection="$(collection_dir "$config")"
    [ -d "$collection" ] || failure "the $config collection $collection does not exist; run a refresh"
    stamp="$collection/.revision"
    [ -f "$stamp" ] || failure "no revision stamp at $stamp; run scripts/refresh-canonical-bins.sh"
    for key in format revision configuration version platform created krc krld kr32 kr216 kr232 sysroot sysroot_files; do
        grep -q "^$key=" "$stamp" || failure "the stamp $stamp is missing '$key'; run a refresh"
    done
    [ "$(stamp_value "$stamp" format)" = "1" ] || failure "the stamp $stamp has format $(stamp_value "$stamp" format); this script writes format 1"
    [ "$(stamp_value "$stamp" configuration)" = "$config" ] ||
        failure "the stamp $stamp records configuration '$(stamp_value "$stamp" configuration)' but $collection is the $config collection"
    for name in $exe_names; do
        executable="$collection/$name"
        [ -f "$executable" ] || failure "the $config collection is missing $executable"
        actual="$(sha256_file "$executable")"
        expected="$(stamp_value "$stamp" "$name")"
        [ "$actual" = "$expected" ] ||
            failure "$executable does not match its stamp (expected $expected, found $actual); run a refresh"
    done
    sysroot="$collection/share/krc/sysroot"
    [ -d "$sysroot" ] || failure "the $config collection has no staged sysroot at $sysroot"
    manifest="$(sysroot_manifest "$sysroot")"
    actual_hash="${manifest% *}"
    actual_count="${manifest#* }"
    [ "$actual_hash" = "$(stamp_value "$stamp" sysroot)" ] ||
        failure "the $config sysroot does not match its stamp (expected $(stamp_value "$stamp" sysroot), found $actual_hash); run a refresh"
    [ "$actual_count" = "$(stamp_value "$stamp" sysroot_files)" ] ||
        failure "the $config sysroot has $actual_count files but the stamp records $(stamp_value "$stamp" sysroot_files)"
    if ! revision_matches "$revision" "$(stamp_value "$stamp" revision)"; then
        message="the $config collection is revision $(stamp_value "$stamp" revision) but this tree is at $revision; run a refresh"
        if [ "$allow_stale" = "1" ]; then
            echo "refresh-canonical: WARNING: $message" >&2
        else
            failure "$message"
        fi
    fi
    echo "refresh-canonical: $collection PASS (revision $(stamp_value "$stamp" revision), 5 executables + $actual_count sysroot files)"
}

rollback_collection() { # collection backup placed
    collection="$1"
    backup="$2"
    for rel in $3; do
        rm -rf "$collection/$rel"
    done
    for rel in $managed; do
        if [ -e "$backup/$rel" ]; then
            mkdir -p "$collection/$(dirname "$rel")"
            mv "$backup/$rel" "$collection/$rel" ||
                failure "cannot restore $collection/$rel from $backup; the collection is incomplete"
        fi
    done
    rm -rf "$backup"
}

swap_collection() { # collection staging
    collection="$1"
    staging="$2"
    backup="$collection/.refresh-backup"
    [ ! -e "$backup" ] ||
        failure "a previous refresh left $backup in place; inspect it and remove it, then run the refresh again"
    mkdir -p "$backup" || failure "cannot create $backup"
    for rel in $managed; do
        [ -e "$collection/$rel" ] || continue
        mkdir -p "$backup/$(dirname "$rel")"
        mv "$collection/$rel" "$backup/$rel" || {
            rollback_collection "$collection" "$backup" ""
            failure "cannot move the previous $collection/$rel aside; the collection was restored"
        }
    done
    placed=""
    for rel in $managed; do
        [ -e "$staging/$rel" ] || failure "the staged set is missing $rel"
        mkdir -p "$collection/$(dirname "$rel")"
        mv "$staging/$rel" "$collection/$rel" || {
            rollback_collection "$collection" "$backup" "$placed"
            failure "cannot place $collection/$rel; the previous collection was restored"
        }
        placed="$placed $rel"
    done
    rm -rf "$backup"
}

refresh_configuration() { # configuration
    config="$1"
    preset_name="${preset:-$(default_preset "$config")}"
    build_root="${build_dir:-$(default_build_dir "$preset_name")}"
    collection="$(collection_dir "$config")"

    # Fail before a long build when the collection is in use and this run is
    # not allowed to stop it; the authoritative check runs again before the swap.
    assert_collection_unlocked "$config" 1

    if [ "$skip_build" = "0" ]; then
        build_configuration "$preset_name" "$build_root" "$config"
    elif [ ! -d "$build_root" ]; then
        failure "--build-dir $build_root does not exist"
    fi

    staging_root="$root/.tmp/refresh-canonical"
    staging="$staging_root/$config-$$"
    mkdir -p "$staging" || failure "cannot create $staging"
    trap 'rm -rf "$staging"' EXIT HUP INT TERM

    for name in $exe_names; do
        source="$(resolve_build_executable "$build_root" "$config" "$name")"
        cp "$source" "$staging/$name" || failure "cannot stage $name from $source"
    done
    sysroot_source="$(resolve_build_sysroot "$build_root")"
    mkdir -p "$staging/share/krc"
    cp -R "$sysroot_source" "$staging/share/krc/sysroot" ||
        failure "cannot stage the sysroot from $sysroot_source"

    probe="$("$staging/krc" --version 2>&1)" || failure "the staged compiler --version failed: $probe"
    version="$(printf '%s\n' "$probe" | sed -n 's/^krc \([^ ]*\).*/\1/p' | head -1)"
    reported_revision="$(printf '%s\n' "$probe" | sed -n 's/.*revision \([0-9a-fA-F]*\).*/\1/p' | head -1)"
    reported_build="$(printf '%s\n' "$probe" | sed -n 's/.*build \(Debug\|Release\).*/\1/p' | head -1)"
    [ -n "$version" ] || failure "cannot read the version from the staged compiler: $probe"
    [ -n "$reported_revision" ] || failure "cannot read the revision from the staged compiler: $probe"
    [ "$reported_revision" != "unknown" ] ||
        failure "the built compiler reports revision 'unknown'; it was built without a git checkout"
    if [ -n "$reported_build" ] && [ "$reported_build" != "$config" ]; then
        failure "the built compiler reports build '$reported_build' but $config was requested; the build directory is stale"
    fi
    revision_matches "$revision" "$reported_revision" ||
        failure "the built compiler reports revision $reported_revision but this tree is at $revision; the build directory is stale - delete it and configure again"

    manifest="$(sysroot_manifest "$staging/share/krc/sysroot")"
    manifest_hash="${manifest% *}"
    manifest_count="${manifest#* }"
    stamp="$staging/.revision"
    {
        echo "# kr canonical collection - written by scripts/refresh-canonical-bins.sh"
        echo "format=1"
        echo "revision=$revision"
        echo "configuration=$config"
        echo "version=$version"
        echo "platform=linux-x64"
        echo "created=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
        for name in $exe_names; do
            echo "$name=$(sha256_file "$staging/$name")"
        done
        echo "sysroot=$manifest_hash"
        echo "sysroot_files=$manifest_count"
    } >"$stamp" || failure "cannot write $stamp"

    # The build may have taken minutes; a process may have started since the
    # preflight. This check is the one that guards the swap.
    assert_collection_unlocked "$config"

    swap_collection "$collection" "$staging"
    echo "refresh-canonical: $collection refreshed to revision $revision ($config; $manifest_count sysroot files)"
}

if [ "$check" = "1" ]; then
    for configuration in $(printf '%s' "$configurations" | tr ',' ' '); do
        check_collection "$configuration"
    done
else
    for configuration in $(printf '%s' "$configurations" | tr ',' ' '); do
        refresh_configuration "$configuration"
    done
fi
echo "refresh-canonical: PASS"
