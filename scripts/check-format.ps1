<#
.SYNOPSIS
    clang-format gate: the exact file set and invocation windows-ci.yml runs.

.DESCRIPTION
    One script so the workflow and scripts/ci-local.ps1 cannot drift on the
    file set or the invocation. Check-only; the pre-commit hook is the autofix
    path.

    The version is the one scripts/tools.ps1 pins (the PyPI wheel, installed
    with pipx in CI and pip by scripts/install-deps.ps1). Another version
    disagrees on braced-init lists, so a different one fails here before it
    can pass or fail the files for the wrong reason.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
Set-Location (Split-Path -Parent $PSScriptRoot)
. (Join-Path $PSScriptRoot 'tools.ps1')

# The pinned one wherever it sits on PATH: Visual Studio's vcvars puts its own
# bundled clang-format (19.x with VS 17.14) ahead of pip's, and so does LLVM.
$seen = @()
$clangFormat = Find-PinnedTool -Name 'clang-format' -Version $DishClangFormatVersion -Seen ([ref]$seen)
if (-not $clangFormat) {
    $onPath = if ($seen) { $seen -join ', ' } else { 'none' }
    throw "no clang-format $DishClangFormatVersion on PATH (found: $onPath). pip install clang-format==$DishClangFormatVersion."
}
Write-Output "Using $clangFormat ($DishClangFormatVersion)"

$files = @(git ls-files 'src/*.cpp' 'src/*.h' 'tests/*.cpp' 'tests/*.h')
if ($files.Count -eq 0) { throw 'git ls-files found no sources for the format gate' }
# Batch invocations to stay well below Windows' 32,767-char CreateProcess command-line limit.
$batchSize = 200
$failed = $false
for ($i = 0; $i -lt $files.Count; $i += $batchSize) {
    $end = [Math]::Min($i + $batchSize - 1, $files.Count - 1)
    $chunk = $files[$i..$end]
    & $clangFormat --dry-run --Werror @chunk
    if ($LASTEXITCODE -ne 0) { $failed = $true }
}
if ($failed) { throw 'clang-format check failed' }
Write-Output "clang-format: OK ($($files.Count) files)"
