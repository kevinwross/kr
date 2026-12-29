#!/bin/sh
# Asserts the suite's row counts against scripts/row-counts.tsv.
#
#   assert-rows.sh <preset> [--exclude-label <label-regex>]
#
# Prints the table and exits non-zero on the first mismatch. The gates call it
# after a passing ctest run, so a row that disappeared without the table being
# updated fails the gate instead of making the suite greener. A preset with
# "sanitize" in its name uses the [sanitize] section. With --exclude-label the
# matching *-quick section is used (sanitize-quick or sanitize-quick-arm64);
# the value is a CTest label regex passed verbatim to `ctest -LE`, for example
# `extended|arm64-extended`.
set -eu

preset="${1:?usage: assert-rows.sh <preset> [--exclude-label <label-regex>]}"
shift
exclude_label=""
while [ $# -gt 0 ]; do
    case "$1" in
        --exclude-label)
            shift
            exclude_label="${1:-}"
            [ -n "$exclude_label" ] || {
                echo "assert-rows: --exclude-label needs a value" >&2
                exit 2
            }
            ;;
        --exclude-label=*) exclude_label="${1#--exclude-label=}" ;;
        *)
            echo "assert-rows: unknown option '$1'" >&2
            exit 2
            ;;
    esac
    shift
done
root="$(cd "$(dirname "$0")/.." && pwd)"
table="$root/scripts/row-counts.tsv"

case "$preset" in
    *sanitize*) section="sanitize" ;;
    *) section="default" ;;
esac
if [ -n "$exclude_label" ]; then
    section="$section-quick"
fi
# Linux x64 has one Linux-only SDL row, so its own default section takes
# precedence. The ARM64 suite omits the two x64-only path/font goldens; its
# table is the same except for those rows. A missing arch section falls back
# to the all-platform one.
machine="$(uname -m 2>/dev/null || echo unknown)"
case "$machine" in
    x86_64|amd64)
        if [ "$section" = "default" ] && grep -qxF "[linux]" "$table"; then
            section="linux"
        fi
        ;;
    aarch64|arm64|ARM64)
        if [ "$section" = "default" ]; then
            arch_section="arm64"
        else
            arch_section="$section-arm64"
        fi
        if grep -qxF "[$arch_section]" "$table"; then
            section="$arch_section"
        fi
        ;;
esac

if [ -n "$exclude_label" ]; then
    rows="$(ctest --preset "$preset" -LE "$exclude_label" -N 2>/dev/null | sed -n 's/^ *Test *#[0-9][0-9]*: //p' | sed 's/ \.*$//')"
else
    rows="$(ctest --preset "$preset" -N 2>/dev/null | sed -n 's/^ *Test *#[0-9][0-9]*: //p' | sed 's/ \.*$//')"
fi
total="$(printf '%s\n' "$rows" | sed '/^$/d' | wc -l | tr -d ' ')"

entries="$(awk -v section="[$section]" '
    $0 == section { inside = 1; next }
    /^\[/ { inside = 0 }
    inside && $0 !~ /^#/ && NF > 0 { print }
' "$table")"
if [ -z "$entries" ]; then
    echo "assert-rows: no [$section] section in $table" >&2
    exit 1
fi

failed=0
sum=0
printf '%-8s %6s %6s\n' "rows" "found" "want"
while IFS=$(printf '\t') read -r prefix expected; do
    case "$prefix" in
        ''|'#'*) continue ;;
    esac
    if [ "$prefix" = "other" ]; then
        continue
    fi
    if [ "$prefix" = "total" ]; then
        found="$total"
    else
        found="$(printf '%s\n' "$rows" | grep -c "^$prefix")"
        sum=$((sum + found))
    fi
    printf '%-8s %6s %6s\n' "$prefix" "$found" "$expected"
    if [ "$found" != "$expected" ]; then
        failed=1
    fi
done <<EOF
$entries
EOF

other=$((total - sum))
want_other="$(printf '%s\n' "$entries" | awk -F '\t' '$1 == "other" { print $2 }')"
want_total="$(printf '%s\n' "$entries" | awk -F '\t' '$1 == "total" { print $2 }')"
printf '%-8s %6s %6s\n' "other" "$other" "$want_other"
if [ "$other" != "$want_other" ] || [ "$total" != "$want_total" ]; then
    failed=1
fi

if [ "$failed" != "0" ]; then
    echo "assert-rows: $preset does not match scripts/row-counts.tsv [$section]" >&2
    exit 1
fi
echo "assert-rows: $preset matches scripts/row-counts.tsv [$section] ($total rows)"
