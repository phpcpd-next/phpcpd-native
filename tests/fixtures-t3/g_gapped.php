<?php
namespace App;
class Conduit
{
    public function run(array $items, int $limit): array
    {
        $out = [];
        $count = 0;
        foreach ($items as $key => $value) {
            $scaled = $value * 2;
            $shifted = $scaled + $key;
            $out[$key] = $shifted;
            $logged = $shifted - 1;
            $count = $count + 1;
            if ($count >= $limit) {
                break;
            }
        }
        return $out;
    }
}
