#!/opt/homebrew/bin/bash
# Text-reporter differential: compare `build/phpcpd-detect --format text` against
# the REAL phpcpd DefaultStrategy + Log\Text (bin/dump-text.php) over a directory
# of PHP files, in raw / fuzzy / type-anchored, both non-verbose and verbose.
# Byte-exact rendered output required.
#
# Usage:
#   bin/run-text-differential.sh                        # default dirs
#   bin/run-text-differential.sh [--min-tokens N] DIR
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
NATIVE="$ROOT/build/phpcpd-detect"
ORACLE="$ROOT/bin/dump-text.php"
PHPCPD="${PHPCPD_ROOT:-/Users/studiox/Downloads/phpcpd}"

if [[ ! -x "$NATIVE" ]]; then
    echo "native tool not built ($NATIVE). run: make" >&2
    exit 2
fi

min_tokens=20
dirs=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        --min-tokens) min_tokens="$2"; shift 2 ;;
        *) dirs+=("$1"); shift ;;
    esac
done
if [[ ${#dirs[@]} -eq 0 ]]; then
    dirs=("$ROOT/tests/fixtures" "$PHPCPD/src")
fi

total_pass=0 total_fail=0
declare -a failed
for dir in "${dirs[@]}"; do
    [[ -d "$dir" ]] || continue
    mapfile -t files < <(find "$dir" -name '*.php' | sort)
    [[ ${#files[@]} -gt 0 ]] || continue

    for mode in "" "--fuzzy" "--type-anchored"; do
        for vflag in "" "--verbose"; do
            label="${mode:-raw}${vflag:+ +verbose}"
            if diff -q \
                <(php "$ORACLE" --min-tokens "$min_tokens" $mode $vflag "${files[@]}" 2>/dev/null) \
                <("$NATIVE" --format text --min-tokens "$min_tokens" $mode $vflag "${files[@]}" 2>/dev/null) \
                >/dev/null 2>&1; then
                total_pass=$((total_pass + 1))
                printf 'PASS  %-20s %s\n' "$label" "$dir"
            else
                total_fail=$((total_fail + 1))
                failed+=("[$label] $dir")
                printf 'FAIL  %-20s %s\n' "$label" "$dir"
            fi
        done
    done
done

echo "---- text differential totals: PASS=$total_pass FAIL=$total_fail ----"
if (( total_fail > 0 )); then
    printf '  MISMATCH: %s\n' "${failed[@]}"
    exit 1
fi
