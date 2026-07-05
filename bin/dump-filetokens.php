#!/usr/bin/env php
<?php
/**
 * Oracle for the native signature layer: drives the REAL phpcpd
 * DefaultStrategy::tokenize() and dumps the resulting FileTokens as NDJSON,
 * one object per significant token, byte-compatible with build/filetokens-dump.
 *
 * Testing against the shipped DefaultStrategy (not a re-derivation) means a
 * misreading of the algorithm can't hide in both sides at once.
 *
 * Usage: dump-filetokens.php [--fuzzy|--type-anchored] <file.php>
 */
declare(strict_types=1);

// --- minimal PSR-4 autoloader for the phpcpd source tree ------------------
// (phpcpd maps its root namespace to src/, src/CLI/, src/Exceptions/.)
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
use LucianoPereira\PhpcpdNext\Detector\Strategy\DefaultStrategy;
use LucianoPereira\PhpcpdNext\Detector\Strategy\StrategyConfiguration;

// --- args -----------------------------------------------------------------
$fuzzy = false;
$typeAnchored = false;
$path = null;
foreach (array_slice($argv, 1) as $arg) {
    if ($arg === '--fuzzy') {
        $fuzzy = true;
    } elseif ($arg === '--type-anchored') {
        $typeAnchored = true;
    } else {
        $path = $arg;
    }
}
if ($path === null || !is_file($path)) {
    fwrite(STDERR, "usage: dump-filetokens.php [--fuzzy|--type-anchored] <file.php>\n");
    exit(1);
}

$args = new Arguments(
    directories: [],
    suffixes: [],
    exclude: [],
    pmdCpdXmlLogfile: null,
    linesThreshold: 1,
    tokensThreshold: 70,
    fuzzy: $fuzzy,
    verbose: false,
    help: false,
    version: false,
    algorithm: null,
    editDistance: 0,
    headEquality: 0,
    typeAnchored: $typeAnchored,
);

$strategy  = new DefaultStrategy(new StrategyConfiguration($args));
$fileTokens = $strategy->tokenize((string) file_get_contents($path));

$signature      = $fileTokens->signature;
$tokenLines     = $fileTokens->tokenLines;
$tokenRealLines = $fileTokens->tokenRealLines;
$count          = intdiv(strlen($signature), 5);

echo json_encode(['lines' => $fileTokens->numberOfLines, 'tokens' => $count]) . "\n";
for ($i = 0; $i < $count; $i++) {
    $rec = substr($signature, $i * 5, 5);
    $tb  = ord($rec[0]);
    $crc = (ord($rec[1]) << 24) | (ord($rec[2]) << 16) | (ord($rec[3]) << 8) | ord($rec[4]);
    echo json_encode([
        'i'   => $i,
        'tb'  => $tb,
        'crc' => $crc,
        'cl'  => $tokenLines[$i],
        'rl'  => $tokenRealLines[$i],
    ]) . "\n";
}
