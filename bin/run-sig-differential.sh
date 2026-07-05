#!/opt/homebrew/bin/bash
# Signature-layer differential test: compare build/filetokens-dump against the
# real phpcpd DefaultStrategy::tokenize() (bin/dump-filetokens.php) over every
# corpus file, in all three normalization modes. Byte-exact match required.
#
# Usage:
#   bin/run-sig-differential.sh                 # libphptok/tests/corpus
#   bin/run-sig-differential.sh path/to/dir     # also recurse a directory
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
NATIVE="$ROOT/build/filetokens-dump"
ORACLE="$ROOT/bin/dump-filetokens.php"

if [[ ! -x "$NATIVE" ]]; then
    echo "native tool not built ($NATIVE). run: make" >&2
    exit 2
fi

files=()
while IFS= read -r f; do files+=("$f"); done \
    < <(find "$ROOT/libphptok/tests/corpus" -name '*.php' 2>/dev/null)
for arg in "$@"; do
    if [[ -d "$arg" ]]; then
        while IFS= read -r f; do files+=("$f"); done < <(find "$arg" -name '*.php' 2>/dev/null)
    elif [[ -f "$arg" ]]; then
        files+=("$arg")
    fi
done

total_pass=0 total_fail=0
declare -a failed
for mode in "" "--fuzzy" "--type-anchored"; do
    pass=0 fail=0 skip=0
    for f in "${files[@]}"; do
        if [[ -z "$(php "$ORACLE" $mode "$f" 2>/dev/null)" ]]; then
            skip=$((skip + 1)); continue
        fi
        if diff -q <(php "$ORACLE" $mode "$f" 2>/dev/null) <("$NATIVE" $mode "$f" 2>/dev/null) >/dev/null 2>&1; then
            pass=$((pass + 1))
        else
            fail=$((fail + 1)); failed+=("[${mode:-raw}] $f")
        fi
    done
    printf 'signature differential [%-14s]: PASS=%d FAIL=%d SKIP=%d\n' "${mode:-raw}" "$pass" "$fail" "$skip"
    total_pass=$((total_pass + pass)); total_fail=$((total_fail + fail))
done

echo "---- totals: PASS=$total_pass FAIL=$total_fail ----"
if (( total_fail > 0 )); then
    printf '  MISMATCH: %s\n' "${failed[@]}"
    exit 1
fi
