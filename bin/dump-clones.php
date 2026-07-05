#!/usr/bin/env php
<?php
/**
 * Oracle for the native Rabin-Karp detector: drives the REAL phpcpd
 * DefaultStrategy over the given files (in order) and dumps the resulting
 * clones as NDJSON, byte-compatible with build/phpcpd-detect.
 *
 * Usage: dump-clones.php [--min-tokens N] [--min-lines M]
 *                        [--fuzzy|--type-anchored] <file.php>...
 */
declare(strict_types=1);

$phpcpdRoot = getenv('PHPCPD_ROOT') ?: '/Users/studiox/Downloads/phpcpd';
$bases = ['src/', 'src/CLI/', 'src/Exceptions/'];
spl_autoload_register(static function (string $class) use ($phpcpdRoot, $bases): void {
    $prefix = 'LucianoPereira\\PhpcpdNext\\';
    if (!str_starts_with($class, $prefix)) {
        return;
    }
    $rel = str_replace('\\', '/', substr($class, strlen($prefix))) . '.php';
    foreach ($bases as $base) {
        $path = "$phpcpdRoot/$base$rel";
        if (is_file($path)) {
            require $path;
            return;
        }
    }
});

use LucianoPereira\PhpcpdNext\Arguments;
use LucianoPereira\PhpcpdNext\CodeCloneMap;
use LucianoPereira\PhpcpdNext\Detector\Strategy\DefaultStrategy;
use LucianoPereira\PhpcpdNext\Detector\Strategy\StrategyConfiguration;
use LucianoPereira\PhpcpdNext\Detector\Strategy\SuffixTreeStrategy;
use LucianoPereira\PhpcpdNext\Detector\Strategy\TokenBagStrategy;

$minTokens = 70;
$minLines = 5;
$editDistance = 0;
$headEquality = 0;
$similarity = 0.7;
$algorithm = 'rabin-karp';
$fuzzy = false;
$typeAnchored = false;
$files = [];
$argvv = array_slice($argv, 1);
for ($i = 0; $i < count($argvv); $i++) {
    $a = $argvv[$i];
    if ($a === '--min-tokens') {
        $minTokens = (int) $argvv[++$i];
    } elseif ($a === '--min-lines') {
        $minLines = (int) $argvv[++$i];
    } elseif ($a === '--edit-distance') {
        $editDistance = (int) $argvv[++$i];
    } elseif ($a === '--head-equality') {
        $headEquality = (int) $argvv[++$i];
    } elseif ($a === '--min-similarity') {
        $similarity = (float) $argvv[++$i];
    } elseif ($a === '--algorithm') {
        $algorithm = $argvv[++$i];
    } elseif ($a === '--fuzzy') {
        $fuzzy = true;
    } elseif ($a === '--type-anchored') {
        $typeAnchored = true;
    } else {
        $files[] = $a;
    }
}
if ($files === []) {
    fwrite(STDERR, "usage: dump-clones.php [--min-tokens N] [--min-lines M] [--fuzzy|--type-anchored] <file.php>...\n");
    exit(1);
}

$args = new Arguments(
    directories: [],
    suffixes: [],
    exclude: [],
    pmdCpdXmlLogfile: null,
    linesThreshold: $minLines,
    tokensThreshold: $minTokens,
    fuzzy: $fuzzy,
    verbose: false,
    help: false,
    version: false,
    algorithm: null,
    editDistance: $editDistance,
    headEquality: $headEquality,
    similarity: $similarity,
    typeAnchored: $typeAnchored,
);

$config   = new StrategyConfiguration($args);
$strategy = match ($algorithm) {
    'suffixtree' => new SuffixTreeStrategy($config),
    'tokenbag'   => new TokenBagStrategy($config),
    default      => new DefaultStrategy($config),
};
$result   = new CodeCloneMap();
foreach ($files as $file) {
    $strategy->processFile($file, $result);
}
$strategy->postProcess();

$clones = $result->clones();
echo json_encode([
    'clones'          => count($clones),
    'duplicatedLines' => $result->numberOfDuplicatedLines(),
    'lines'           => $result->numberOfLines(),
]) . "\n";
foreach ($clones as $clone) {
    $files = [];
    foreach ($clone->files() as $f) {
        $files[] = ['path' => $f->name(), 'line' => $f->startLine()];
    }
    echo json_encode([
        'files'  => $files,
        'lines'  => $clone->numberOfLines(),
        'tokens' => $clone->numberOfTokens(),
    ], JSON_UNESCAPED_SLASHES) . "\n";
}
