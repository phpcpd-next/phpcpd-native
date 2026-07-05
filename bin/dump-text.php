#!/usr/bin/env php
<?php
/**
 * Oracle for the native text reporter: drives the REAL phpcpd DefaultStrategy
 * and renders with the REAL Log\Text, so build/phpcpd-detect --format text is
 * compared against phpcpd's actual human-readable output.
 *
 * Usage: dump-text.php [--min-tokens N] [--min-lines M]
 *                      [--fuzzy|--type-anchored] [--verbose] <file.php>...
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
use LucianoPereira\PhpcpdNext\Log\Text;

$minTokens = 70;
$minLines = 5;
$editDistance = 0;
$headEquality = 0;
$similarity = 0.7;
$algorithm = 'rabin-karp';
$fuzzy = false;
$typeAnchored = false;
$verbose = false;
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
    } elseif ($a === '--verbose') {
        $verbose = true;
    } else {
        $files[] = $a;
    }
}
if ($files === []) {
    fwrite(STDERR, "usage: dump-text.php [--min-tokens N] [--min-lines M] [--fuzzy|--type-anchored] [--verbose] <file.php>...\n");
    exit(1);
}

$args = new Arguments(
    directories: [], suffixes: [], exclude: [], pmdCpdXmlLogfile: null,
    linesThreshold: $minLines, tokensThreshold: $minTokens, fuzzy: $fuzzy,
    verbose: $verbose, help: false, version: false, algorithm: null,
    editDistance: $editDistance, headEquality: $headEquality,
    similarity: $similarity, typeAnchored: $typeAnchored,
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

(new Text())->printResult($result, $verbose);
