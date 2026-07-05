#!/opt/homebrew/bin/bash
# Suffix-tree (Type-3) differential: compare build/phpcpd-detect --algorithm
# suffixtree against the REAL phpcpd SuffixTreeStrategy, for BOTH the JSON clone
# dump and the rendered text, across raw / fuzzy / type-anchored. Byte-exact.
#
# Usage:
#   bin/run-suffixtree-differential.sh                         # default dirs
#   bin/run-suffixtree-differential.sh [--min-tokens N] [--edit-distance E] DIR
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
NATIVE="$ROOT/build/phpcpd-detect"
CLONE_ORACLE="$ROOT/bin/dump-clones.php"
TEXT_ORACLE="$ROOT/bin/dump-text.php"
PHPCPD="${PHPCPD_ROOT:-/Users/studiox/Downloads/phpcpd}"

if [[ ! -x "$NATIVE" ]]; then
    echo "native tool not built ($NATIVE). run: make" >&2
    exit 2
fi

min_tokens=25
edit_distance=5
dirs=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        --min-tokens)    min_tokens="$2"; shift 2 ;;
        --edit-distance) edit_distance="$2"; shift 2 ;;
        *) dirs+=("$1"); shift ;;
    esac
done
if [[ ${#dirs[@]} -eq 0 ]]; then
    dirs=("$ROOT/tests/fixtures" "$ROOT/tests/fixtures-t3" "$PHPCPD/src")
fi

common=(--algorithm suffixtree --min-tokens "$min_tokens" --edit-distance "$edit_distance")
total_pass=0 total_fail=0
declare -a failed
for dir in "${dirs[@]}"; do
    [[ -d "$dir" ]] || continue
    mapfile -t files < <(find "$dir" -name '*.php' | sort)
    [[ ${#files[@]} -gt 0 ]] || continue

    for mode in "" "--fuzzy" "--type-anchored"; do
        # JSON clone dump
        if diff -q <(php "$CLONE_ORACLE" "${common[@]}" $mode "${files[@]}" 2>/dev/null) \
                    <("$NATIVE"        "${common[@]}" $mode "${files[@]}" 2>/dev/null) >/dev/null 2>&1; then
            total_pass=$((total_pass + 1)); printf 'PASS  json %-14s %s\n' "${mode:-raw}" "$dir"
        else
            total_fail=$((total_fail + 1)); failed+=("json [${mode:-raw}] $dir"); printf 'FAIL  json %-14s %s\n' "${mode:-raw}" "$dir"
        fi
        # rendered text
        if diff -q <(php "$TEXT_ORACLE" "${common[@]}" $mode "${files[@]}" 2>/dev/null) \
                    <("$NATIVE" --format text "${common[@]}" $mode "${files[@]}" 2>/dev/null) >/dev/null 2>&1; then
            total_pass=$((total_pass + 1)); printf 'PASS  text %-14s %s\n' "${mode:-raw}" "$dir"
        else
            total_fail=$((total_fail + 1)); failed+=("text [${mode:-raw}] $dir"); printf 'FAIL  text %-14s %s\n' "${mode:-raw}" "$dir"
        fi
    done
done

echo "---- suffixtree differential totals: PASS=$total_pass FAIL=$total_fail ----"
if (( total_fail > 0 )); then
    printf '  MISMATCH: %s\n' "${failed[@]}"
    exit 1
fi
