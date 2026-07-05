#!/opt/homebrew/bin/bash
# File-discovery differential: compare `phpcpd-detect --list-files` against the
# REAL phpcpd Util\FileFinder (bin/dump-files.php), across a few suffix/exclude
# combinations. Byte-exact file lists required. (Detection over a matching list
# is already proven by the other suites, so a matching list => matching
# directory-mode output.)
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
NATIVE="$ROOT/build/phpcpd-detect"
ORACLE="$ROOT/bin/dump-files.php"
PHPCPD="${PHPCPD_ROOT:-/Users/studiox/Downloads/phpcpd}"

if [[ ! -x "$NATIVE" ]]; then
    echo "native tool not built ($NATIVE). run: make" >&2
    exit 2
fi

# each case: a set of finder args + target dir(s)
cases=(
    "$PHPCPD/src"
    "$PHPCPD"
    "--exclude Cache $PHPCPD/src"
    "--exclude */SuffixTree/* $PHPCPD/src"
    "--exclude */SuffixTree/* --exclude Log $PHPCPD/src"
    "--suffix .md $PHPCPD"
    "$ROOT/tests"
)

pass=0 fail=0
declare -a failed
for args in "${cases[@]}"; do
    if diff -q <(php "$ORACLE" $args 2>/dev/null) \
                <("$NATIVE" --list-files $args 2>/dev/null) >/dev/null 2>&1; then
        pass=$((pass + 1)); printf 'PASS  %s\n' "$args"
    else
        fail=$((fail + 1)); failed+=("$args"); printf 'FAIL  %s\n' "$args"
    fi
done

echo "---- finder differential totals: PASS=$pass FAIL=$fail ----"
if (( fail > 0 )); then
    printf '  MISMATCH: %s\n' "${failed[@]}"
    exit 1
fi
