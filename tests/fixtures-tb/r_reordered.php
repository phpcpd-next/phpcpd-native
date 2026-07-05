<?php
namespace App;
class Maker
{
    public function assemble(int $a, int $b, int $c): int
    {
        $third = $a + $c;
        $first = $a + $b;
        $fifth = $third * $first;
        $second = $b + $c;
        $fourth = $first * $second;
        $sixth = $fourth + $fifth;
        return $sixth;
    }
}
