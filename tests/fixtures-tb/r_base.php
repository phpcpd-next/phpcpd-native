<?php
namespace App;
class Builder
{
    public function assemble(int $a, int $b, int $c): int
    {
        $first = $a + $b;
        $second = $b + $c;
        $third = $a + $c;
        $fourth = $first * $second;
        $fifth = $third * $first;
        $sixth = $fourth + $fifth;
        return $sixth;
    }
}
