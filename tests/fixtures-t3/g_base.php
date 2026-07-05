<?php
namespace App;
class Pipeline
{
    public function run(array $items, int $limit): array
    {
        $out = [];
        $count = 0;
        foreach ($items as $key => $value) {
            $scaled = $value * 2;
            $shifted = $scaled + $key;
            $out[$key] = $shifted;
            $count = $count + 1;
            if ($count >= $limit) {
                break;
            }
        }
        return $out;
    }
}
