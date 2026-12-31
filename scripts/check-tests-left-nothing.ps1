<#
.SYNOPSIS
    Fails when a test run left something in the runner's own registry or profile.

.DESCRIPTION
    CI only. A fresh runner holds nothing of Dish's, so whatever is in these
    places after the tests was written by one, through whatever route.
    tests/HermeticProcess.cpp is what keeps them out: it gives every test
    process a registry hive and a profile folder of its own. On a developer's
    machine the same places hold a real Dish's settings.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'

$left = @(
    'HKCU:\Software\Dish*'
    'HKCU:\Software\TinkerNorth*'
    foreach ($profileFolder in $env:LOCALAPPDATA, $env:APPDATA) {
        "$profileFolder\Dish*"
        "$profileFolder\TinkerNorth*"
        "$profileFolder\qttest" # where Qt's test mode puts QStandardPaths
    }
) | Where-Object { Test-Path $_ }

if ($left) { throw "The tests wrote outside their own process: $($left -join ', ')" }
Write-Output "The tests left nothing in this account's registry or profile."
