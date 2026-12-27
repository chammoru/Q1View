param([string]$StoreListingPath = "$PSScriptRoot/../docs/STORE_LISTING.md")
$ErrorActionPreference = 'Stop'

function Get-StoreListingBlock {
    param([Parameter(Mandatory = $true)][string]$HeadingPattern)

    if (-not (Test-Path $StoreListingPath)) {
        return ""
    }

    $lines = Get-Content $StoreListingPath -Encoding utf8
    $inSection = $false
    $inFence = $false
    $block = New-Object System.Collections.Generic.List[string]

    foreach ($line in $lines) {
        if (-not $inSection) {
            if ($line -match $HeadingPattern) {
                $inSection = $true
            }
            continue
        }
        if ($line -match '^```') {
            if ($inFence) {
                return (($block -join "`n").Trim())
            }
            $inFence = $true
            continue
        }
        if ($inFence) {
            $block.Add($line)
        }
    }

    throw "Missing or incomplete listing block: $HeadingPattern"
}

function Assert-Length([string]$Name, [string]$Value, [int]$Limit) {
    if ([string]::IsNullOrWhiteSpace($Value) -or $Value.Length -gt $Limit) {
        throw "$Name length $($Value.Length) is outside 1..$Limit in $StoreListingPath"
    }
    Write-Verbose "$Name length: $($Value.Length)/$Limit"
}

$description = Get-StoreListingBlock '^## Description '
$short = Get-StoreListingBlock '^## Short description '
Assert-Length Description $description 10000
Assert-Length ShortDescription $short 256
$features = (Get-StoreListingBlock '^## Feature list ') -split "`n"
if ($features.Count -gt 20) { throw 'Store allows at most 20 features' }
foreach ($feature in $features) {
    Assert-Length Feature ($feature -replace '^\d+\.\s*', '') 200
}
[pscustomobject]@{ Description = $description; ShortDescription = $short }
