<?php
namespace App;
class Solo
{
    public function greet(string $name): string
    {
        return "hello " . strtoupper($name) . "!";
    }
}
