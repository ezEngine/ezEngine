# To compress PNG files as much as possible using optipng:
# Run this script with one or more folders and/or PNG files as arguments:
# $ ./optimize-png.ps1 "C:\path\to\folder"
# $ ./optimize-png.ps1 "C:\path\to\image1.png" "C:\path\to\image2.png"
# Folders are searched recursively, 'AssetCache' folders are skipped.
# If no path is given, the current directory is used.

param(
    [Parameter(ValueFromRemainingArguments = $true)]
    [Alias("TargetFolder")]
    [string[]]$Path = @(".")
)

$OptiPng = "$PSScriptRoot\..\..\Data\Tools\Precompiled\optipng\optipng.exe"
$OptiPng = [System.IO.Path]::GetFullPath($OptiPng)

if (-not (Test-Path $OptiPng -PathType Leaf)) {
    Write-Error "optipng not found at '$OptiPng'."
    exit 1
}

# Validate all paths first, so that nothing is modified if one of them is wrong
$Files = foreach ($Item in $Path) {
    if (Test-Path -LiteralPath $Item -PathType Container) {
        Get-ChildItem -LiteralPath $Item -Filter *.png -Recurse -File | Where-Object { $_.FullName -notmatch '\\AssetCache\\' }
    }
    elseif (-not (Test-Path -LiteralPath $Item -PathType Leaf)) {
        Write-Error "'$Item' does not exist."
        exit 1
    }
    elseif ([System.IO.Path]::GetExtension($Item) -ne ".png") {
        Write-Error "'$Item' is not a PNG file."
        exit 1
    }
    else {
        Get-Item -LiteralPath $Item
    }
}

foreach ($File in $Files) {
    & $OptiPng -o7 -quiet "$($File.FullName)"
    if ($LASTEXITCODE -ne 0) {
        Write-Error "Failed to optimize '$($File.FullName)'."
        exit 1
    }
    Write-Host "Optimized in-place: $($File.FullName)" -ForegroundColor Green
}
