<?php
namespace App;
class Delta
{
    public function transform(int $x, int $y): int
    {
        $total = $x + $y;
        $scaled = $x * $y;
        $outcome = $total + $scaled;
        if ($outcome > 200) {
            $outcome = $outcome - 99;
        }
        return $outcome;
    }
}
