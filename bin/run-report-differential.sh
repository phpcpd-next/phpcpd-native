#!/opt/homebrew/bin/bash
# Output-format differential: compare `phpcpd-detect --format json|sarif|pmd`
# against the REAL phpcpd Log\Json / Log\Sarif / Log\PMD loggers
# (bin/dump-report.php), across a few dirs and normalization modes. Byte-exact.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
NATIVE="$ROOT/build/phpcpd-detect"
ORACLE="$ROOT/bin/dump-report.php"
PHPCPD="${PHPCPD_ROOT:-/Users/studiox/Downloads/phpcpd}"

if [[ ! -x "$NATIVE" ]]; then
    echo "native tool not built ($NATIVE). run: make" >&2
    exit 2
fi

# dir : strategy args (kept cheap: rabin-karp + a suffixtree gapped case)
cases=(
    "$ROOT/tests/fixtures|--min-tokens 20"
    "$ROOT/tests/fixtures-t3|--algorithm suffixtree --min-tokens 25 --edit-distance 5"
    "$PHPCPD/src|--min-tokens 12"
)

total_pass=0 total_fail=0
declare -a failed
for entry in "${cases[@]}"; do
    dir="${entry%%|*}"; opts="${entry#*|}"
    [[ -d "$dir" ]] || continue
    mapfile -t files < <(find "$dir" -name '*.php' | sort)
    [[ ${#files[@]} -gt 0 ]] || continue

    for report in json sarif pmd; do
        for mode in "" "--fuzzy"; do
            if diff -q <(php "$ORACLE" --report "$report" $opts $mode "${files[@]}" 2>/dev/null) \
                        <("$NATIVE" --format "$report" $opts $mode "${files[@]}" 2>/dev/null) >/dev/null 2>&1; then
                total_pass=$((total_pass + 1)); printf 'PASS  %-6s %-8s %s\n' "$report" "${mode:-raw}" "$dir"
            else
                total_fail=$((total_fail + 1)); failed+=("$report [${mode:-raw}] $dir"); printf 'FAIL  %-6s %-8s %s\n' "$report" "${mode:-raw}" "$dir"
            fi
        done
    done
done

echo "---- report differential totals: PASS=$total_pass FAIL=$total_fail ----"
if (( total_fail > 0 )); then
    printf '  MISMATCH: %s\n' "${failed[@]}"
    exit 1
fi
