#!/usr/bin/env php
<?php
/**
 * Oracle for the native output formatters: drives the REAL phpcpd strategy +
 * the REAL Log\Json / Log\Sarif / Log\PMD logger and prints the exact bytes it
 * writes, so build/phpcpd-detect --format json|sarif|pmd can be diffed against
 * phpcpd's actual output.
 *
 * Usage: dump-report.php --report json|sarif|pmd [strategy opts] <file>...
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
use LucianoPereira\PhpcpdNext\Log\Json;
use LucianoPereira\PhpcpdNext\Log\PMD;
use LucianoPereira\PhpcpdNext\Log\Sarif;

$report = 'json';
$minTokens = 70; $minLines = 5; $editDistance = 0; $headEquality = 0; $similarity = 0.7;
$algorithm = 'rabin-karp'; $fuzzy = false; $typeAnchored = false;
$files = [];
$argvv = array_slice($argv, 1);
for ($i = 0; $i < count($argvv); $i++) {
    $a = $argvv[$i];
    switch ($a) {
        case '--report':          $report = $argvv[++$i]; break;
        case '--min-tokens':      $minTokens = (int) $argvv[++$i]; break;
        case '--min-lines':       $minLines = (int) $argvv[++$i]; break;
        case '--edit-distance':   $editDistance = (int) $argvv[++$i]; break;
        case '--head-equality':   $headEquality = (int) $argvv[++$i]; break;
        case '--min-similarity':  $similarity = (float) $argvv[++$i]; break;
        case '--algorithm':       $algorithm = $argvv[++$i]; break;
        case '--fuzzy':           $fuzzy = true; break;
        case '--type-anchored':   $typeAnchored = true; break;
        default:                  $files[] = $a; break;
    }
}

$args = new Arguments(
    directories: [], suffixes: [], exclude: [], pmdCpdXmlLogfile: null,
    linesThreshold: $minLines, tokensThreshold: $minTokens, fuzzy: $fuzzy,
    verbose: false, help: false, version: false, algorithm: null,
    editDistance: $editDistance, headEquality: $headEquality,
    similarity: $similarity, typeAnchored: $typeAnchored,
);
$config = new StrategyConfiguration($args);
$strategy = match ($algorithm) {
    'suffixtree' => new SuffixTreeStrategy($config),
    'tokenbag'   => new TokenBagStrategy($config),
    default      => new DefaultStrategy($config),
};
$result = new CodeCloneMap();
foreach ($files as $file) {
    $strategy->processFile($file, $result);
}
$strategy->postProcess();

$tmp = tempnam(sys_get_temp_dir(), 'phpcpd-report');
$logger = match ($report) {
    'sarif' => new Sarif($tmp),
    'pmd'   => new PMD($tmp),
    default => new Json($tmp),
};
$logger->process($result);
echo file_get_contents($tmp);
unlink($tmp);
