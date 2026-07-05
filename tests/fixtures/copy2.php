<?php
namespace App;
class Gamma
{
    public function compute(int $a, int $b): int
    {
        $sum = $a + $b;
        $product = $a * $b;
        $result = $sum + $product;
        if ($result > 100) {
            $result = $result - 50;
        }
        return $result;
    }
}
