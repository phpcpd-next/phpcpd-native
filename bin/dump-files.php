#!/usr/bin/env php
<?php
/**
 * Oracle for the native directory walker: drives the REAL phpcpd
 * Util\FileFinder over the given directories and prints the resolved file list
 * (sorted, deduped), byte-compatible with `phpcpd-detect --list-files`.
 *
 * Usage: dump-files.php [--suffix .ext]... [--exclude PATTERN]... <dir>...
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

use LucianoPereira\PhpcpdNext\Util\FileFinder;

// suffixes seeded with '.php' (as ArgumentsBuilder does); --suffix appends.
$suffixes = ['.php'];
$excludes = [];
$dirs = [];
$argvv = array_slice($argv, 1);
for ($i = 0; $i < count($argvv); $i++) {
    $a = $argvv[$i];
    if ($a === '--suffix') {
        $suffixes[] = $argvv[++$i];
    } elseif ($a === '--exclude') {
        $excludes[] = $argvv[++$i];
    } else {
        $dirs[] = $a;
    }
}

foreach ((new FileFinder())->find($dirs, $suffixes, $excludes) as $file) {
    echo $file . "\n";
}
