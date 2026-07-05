#!/opt/homebrew/bin/bash
# Clone-detection differential test: compare build/phpcpd-detect against the
# real phpcpd DefaultStrategy (bin/dump-clones.php) over a directory of PHP
# files, in raw / fuzzy / type-anchored modes. Byte-exact clone output required.
#
# Files are processed in a fixed sorted order on both sides (first occurrence =
# clone side A). Default min-tokens is low so the small fixtures produce clones.
#
# Usage:
#   bin/run-clone-differential.sh                        # built-in fixture dirs
#   bin/run-clone-differential.sh [--min-tokens N] DIR   # a specific directory
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
NATIVE="$ROOT/build/phpcpd-detect"
ORACLE="$ROOT/bin/dump-clones.php"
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
# Default targets: our intentional-clone fixtures (exact / 3-way / Type-2 /
# unique) plus phpcpd's full src/ — a real-world tree exercising the detector
# at scale, first-occurrence ordering, and the no-clone path.
if [[ ${#dirs[@]} -eq 0 ]]; then
    dirs=("$ROOT/tests/fixtures" "$PHPCPD/src" "$ROOT/libphptok/tests/corpus")
fi

total_pass=0 total_fail=0
declare -a failed
for dir in "${dirs[@]}"; do
    [[ -d "$dir" ]] || continue
    # Fixed order on both sides.
    mapfile -t files < <(find "$dir" -name '*.php' | sort)
    [[ ${#files[@]} -gt 0 ]] || continue

    for mode in "" "--fuzzy" "--type-anchored"; do
        if diff -q \
            <(php "$ORACLE" --min-tokens "$min_tokens" $mode "${files[@]}" 2>/dev/null) \
            <("$NATIVE" --min-tokens "$min_tokens" $mode "${files[@]}" 2>/dev/null) \
            >/dev/null 2>&1; then
            total_pass=$((total_pass + 1))
            printf 'PASS  %-14s %s\n' "${mode:-raw}" "$dir"
        else
            total_fail=$((total_fail + 1))
            failed+=("[${mode:-raw}] $dir")
            printf 'FAIL  %-14s %s\n' "${mode:-raw}" "$dir"
        fi
    done
done

echo "---- clone differential totals: PASS=$total_pass FAIL=$total_fail ----"
if (( total_fail > 0 )); then
    printf '  MISMATCH: %s\n' "${failed[@]}"
    exit 1
fi
