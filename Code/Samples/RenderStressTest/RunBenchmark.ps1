<#
.SYNOPSIS
Builds the RenderStressTest sample and runs its benchmark cases, then writes a table of the results.

.DESCRIPTION
Each case starts RenderStressTest.exe with '-measure', which renders warm-up frames (-Warmup, 120 by default), averages the
next N frames and writes the frame time and all profiling scopes to a file. This script collects
those files and extracts the numbers that are compared across engines:

  CPU frame      average wall-clock time of one frame
  GPU frame      GPU 'RENDER FRAME' scope
  Depth prepass  GPU 'DepthPrePass' scope
  Forward        GPU 'OpaqueForwardRenderPass' scope
  Shadows        GPU 'ShadowDepth' scope (all shadow views summed)

The Shipping configuration compiles profiling out, so it only reports the CPU frame time.

Cases:
  rest100k    100000 static spheres
  bob1k100k   100000 spheres, the first 1000 move every frame
  bobAll100k  100000 spheres, all of them move every frame
  unique32k   32000 static spheres, each with its own material (no instancing)

By default the script uses its own CMake workspace (Workspace/benchmark), so it does not touch other
builds. The first run generates the solution and builds everything it needs, which takes a while.

Before measuring, the project's assets (and the base data it uses) are transformed once with
ezEditorProcessor from the Dev configuration. If that executable does not exist yet, the whole Dev
solution is built, because the editor processor needs the editor plugins.

.EXAMPLE
./RunBenchmark.ps1
Builds Dev and runs all cases once.

.EXAMPLE
./RunBenchmark.ps1 -Config Dev,Shipping -Runs 3
Builds and measures Dev and Shipping, each case three times, and reports the median.

.EXAMPLE
./RunBenchmark.ps1 -Case unique32k -NoBuild -NoTransform -WorkspaceDir vs2026x64
Re-runs one case with existing binaries from the regular workspace.
#>
param
(
    # Build configurations to build and measure: Debug, Dev, Shipping.
    [string[]] $Config = @('Dev'),

    # Benchmark cases to run: rest100k, bob1k100k, bobAll100k, unique32k.
    [string[]] $Case = @('rest100k', 'bob1k100k', 'bobAll100k', 'unique32k'),

    # Number of frames to average per run (after the warm-up frames).
    [int] $Frames = 300,

    # Number of frames before measuring starts. Fewer make quick checks faster, but the first frames after startup are slower.
    [int] $Warmup = 120,

    # Add the extraction and render timers to the raw results (Dev builds only, see RendererCore/Pipeline/ExtractStats.h).
    # They cost time themselves, so the frame times are not comparable to runs without them.
    [switch] $XStat,

    # How often to run each case. With more than one run, the median of each column is reported.
    [int] $Runs = 1,

    # A run that takes longer than this many seconds is killed and reported as failed. Debug builds may need more.
    [int] $TimeoutSeconds = 300,

    # Folder name below Workspace/ for the CMake solution. The binaries go to Workspace/<name>-output.
    [string] $WorkspaceDir = 'benchmark',

    # CMake target for RunCMake.ps1, when the solution has to be generated.
    [ValidateSet('vs2022x64', 'vs2026x64')][string] $Target = 'vs2026x64',

    # Number of source files cl.exe compiles in parallel per project.
    [int] $CompileThreads = 16,

    # Name of the GPU to use, on machines that have more than one (passed to the app as '-gpu').
    [string] $Gpu = '',

    # Renderer to use, e.g. 'Vulkan' or 'DX11' (passed to the app as '-renderer'). Empty = the build's default.
    # DX11 is only available when the solution was generated with EZ_BUILD_D3D11=ON.
    [string] $Renderer = '',

    # Folder for the results. Defaults to Workspace/<WorkspaceDir>-output/RenderStressTest/<timestamp>.
    [string] $OutDir = '',

    # Use the existing binaries.
    [switch] $NoBuild,

    # Don't transform the project's assets.
    [switch] $NoTransform,

    # Also write every profiling scope into the raw result files, instead of the top 40.
    [switch] $AllScopes
)

$ErrorActionPreference = 'Stop'

# 'pwsh -File' passes "Dev,Shipping" as a single string, so split the lists here.
$Config = @($Config | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
$Case = @($Case | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
foreach ($c in $Config) { if ($c -notin @('Debug', 'Dev', 'Shipping')) { throw "Unknown config '$c'. Use Debug, Dev or Shipping." } }
foreach ($c in $Case) { if ($c -notin @('rest100k', 'bob1k100k', 'bobAll100k', 'unique32k')) { throw "Unknown case '$c'. Use rest100k, bob1k100k, bobAll100k or unique32k." } }

$RepoRoot = (Resolve-Path "$PSScriptRoot/../../..").Path
$CMake = "$RepoRoot/Data/Tools/Precompiled/cmake/bin/cmake.exe"
$SolutionDir = "$RepoRoot/Workspace/$WorkspaceDir"
$ProjectDir = "$RepoRoot/Data/Samples/RenderStressTest"

$Cases = [ordered]@{
    'rest100k'   = @('-spheres', '100000')
    'bob1k100k'  = @('-spheres', '100000', '-bob', '-bob-count', '1000')
    'bobAll100k' = @('-spheres', '100000', '-bob')
    'unique32k'  = @('-spheres', '32000', '-unique')
}

# GPU scope name for each reported column.
$GpuColumns = [ordered]@{
    'GPU frame'     = 'RENDER FRAME'
    'Depth prepass' = 'DepthPrePass'
    'Forward'       = 'OpaqueForwardRenderPass'
    'Shadows'       = 'ShadowDepth'
}

function Invoke-Build([string]$BuildConfig, [string[]]$Targets) {
    $targetArgs = @()
    foreach ($t in $Targets) { $targetArgs += @('--target', $t) }
    Write-Host "Building $($Targets -join ', ') ($BuildConfig)..." -ForegroundColor Cyan
    & $CMake --build $SolutionDir --config $BuildConfig @targetArgs -- -m "-p:CL_MPCount=$CompileThreads" '-v:minimal' '-nologo'
    if ($LASTEXITCODE -ne 0) { throw "Building $($Targets -join ', ') ($BuildConfig) failed." }
}

function Get-BinDir([string]$BuildConfig) {
    $cache = Get-Content "$SolutionDir/CMakeCache.txt" | Where-Object { $_ -like 'EZ_OUTPUT_DIRECTORY_DLL:*' }
    $root = ($cache -split '=', 2)[1]
    $dir = Get-ChildItem $root -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match "^Win.*$BuildConfig" } | Select-Object -First 1
    if ($null -eq $dir) { return $null }
    return $dir.FullName
}

function Get-Median([double[]]$Values) {
    if ($Values.Count -eq 0) { return $null }
    $sorted = $Values | Sort-Object
    $mid = [math]::Floor($sorted.Count / 2)
    if ($sorted.Count % 2 -eq 1) { return $sorted[$mid] }
    return ($sorted[$mid - 1] + $sorted[$mid]) / 2
}

# Reads a file written by '-measure-out': the 'frame' line and the GPU scope totals per frame.
function Read-MeasureFile([string]$Path) {
    $result = @{ 'CPU frame' = $null }
    $section = ''
    foreach ($line in Get-Content $Path) {
        if ($line -match '^frame ([\d.]+) ms') { $result['CPU frame'] = [double]$Matches[1] }
        elseif ($line -like 'gpu scopes*') { $section = 'gpu' }
        elseif ($line -like 'cpu scopes*') { $section = 'cpu' }
        elseif ($section -eq 'gpu' -and $line -match '^\s+([\d.]+) ms\s+(.+) \(\d+ calls\)$') {
            foreach ($col in $GpuColumns.Keys) {
                if ($Matches[2] -eq $GpuColumns[$col]) { $result[$col] = [double]$Matches[1] }
            }
        }
    }
    return $result
}

# --- Solution and build ---

if (-not (Test-Path "$SolutionDir/CMakeCache.txt")) {
    if ($NoBuild) { throw "Workspace/$WorkspaceDir has no solution. Run without -NoBuild first." }
    Write-Host "Generating solution in Workspace/$WorkspaceDir..." -ForegroundColor Cyan
    & powershell -NoProfile -ExecutionPolicy ByPass "$RepoRoot/RunCMake.ps1" -Target $Target -SolutionName "Benchmark" -WorkspaceDir $WorkspaceDir
    if ($LASTEXITCODE -ne 0) { throw "RunCMake.ps1 failed." }
}

if (-not $NoBuild) {
    # ezGameApplication loads these plugins at runtime, so they are not build dependencies of the
    # app. Stale DLLs from an older build crash it when the engine's headers changed in between.
    $targets = @('RenderStressTest')
    # Only targets that are part of the solution: project files of disabled options (e.g. EZ_BUILD_D3D11) stay on disk.
    $solutionFile = Get-ChildItem $SolutionDir -Filter '*.sln*' | Select-Object -First 1
    $solutionText = if ($solutionFile) { Get-Content $solutionFile.FullName -Raw } else { '' }
    foreach ($t in @('InspectorPlugin', 'FileservePlugin', 'McpPlugin', 'ShaderCompilerHLSL', 'ShaderCompilerDXC', 'ShaderCompilerVulkan')) {
        if ($solutionText -match "[/\\]$t\.vcxproj") { $targets += $t }
    }
    foreach ($c in $Config) { Invoke-Build $c $targets }
}

# --- Asset transform ---

if (-not $NoTransform) {
    $devBin = Get-BinDir 'Dev'
    $processor = if ($devBin) { "$devBin/ezEditorProcessor.exe" } else { $null }
    if (-not $processor -or -not (Test-Path $processor)) {
        if ($NoBuild) { throw "ezEditorProcessor.exe (Dev) not found. Run without -NoBuild, or pass -NoTransform." }
        Write-Host "ezEditorProcessor (Dev) does not exist yet, building the whole Dev solution once." -ForegroundColor Yellow
        Invoke-Build 'Dev' @('ALL_BUILD')
        $processor = "$(Get-BinDir 'Dev')/ezEditorProcessor.exe"
    }
    Write-Host "Transforming assets of $ProjectDir..." -ForegroundColor Cyan
    $p = Start-Process $processor -ArgumentList @('-project', "`"$ProjectDir`"", '-transform', 'Default') -PassThru -NoNewWindow -RedirectStandardOutput "$env:TEMP/RenderStressTest-transform.log"
    if (-not $p.WaitForExit(1800 * 1000)) { $p.Kill(); throw "Asset transform did not finish within 30 minutes, see $env:TEMP/RenderStressTest-transform.log" }
    if ($p.ExitCode -ne 0) { throw "Asset transform failed (exit code $($p.ExitCode)), see $env:TEMP/RenderStressTest-transform.log" }
}

# --- Measure ---

if ($OutDir -eq '') {
    $outRoot = Split-Path (Get-BinDir $Config[0]) -Parent | Split-Path -Parent
    $OutDir = "$outRoot/RenderStressTest/$(Get-Date -Format 'yyyy-MM-dd_HH-mm-ss')"
}
New-Item -ItemType Directory -Force $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path

$rows = @()
foreach ($c in $Config) {
    $bin = Get-BinDir $c
    $exe = if ($bin) { "$bin/RenderStressTest.exe" } else { $null }
    if (-not $exe -or -not (Test-Path $exe)) { throw "RenderStressTest.exe ($c) not found. Run without -NoBuild." }

    # The first run after a build is much slower (caches such as the pipeline cache get rebuilt), so do a short run that isn't measured.
    Write-Host "[$c] warm-up run (not measured)..." -ForegroundColor Cyan
    $warmupArgs = @('-spheres', '8000', '-unique', '-bob', '-bob-count', '4000', '-measure', '10', '-nohud')
    if ($Gpu -ne '') { $warmupArgs += @('-gpu', "`"$Gpu`"") }
    if ($Renderer -ne '') { $warmupArgs += @('-renderer', $Renderer) }
    $p = Start-Process $exe -ArgumentList $warmupArgs -PassThru -WorkingDirectory $bin
    if (-not $p.WaitForExit($TimeoutSeconds * 1000)) {
        $p.Kill()
        Write-Warning "[$c] warm-up run killed after $TimeoutSeconds seconds."
    }

    foreach ($name in $Case) {
        $values = @{}
        for ($run = 1; $run -le $Runs; ++$run) {
            $file = "$OutDir/$c-$name-$run.txt"
            $appArgs = $Cases[$name] + @('-measure', "$Frames", '-warmup', "$Warmup", '-nohud', '-measure-out', "`"$file`"")
            if ($XStat) { $appArgs += '-xstat' }
            if ($AllScopes) { $appArgs += '-all-scopes' }
            if ($Gpu -ne '') { $appArgs += @('-gpu', "`"$Gpu`"") }
            if ($Renderer -ne '') { $appArgs += @('-renderer', $Renderer) }

            Write-Host "[$c] $name, run $run/$Runs..." -ForegroundColor Cyan
            $p = Start-Process $exe -ArgumentList $appArgs -PassThru -WorkingDirectory $bin
            # Windows gives background windows less CPU time, which skews the results when the PC is used meanwhile.
            # A higher priority reduces that, but doesn't prevent it entirely.
            try { $p.PriorityClass = [System.Diagnostics.ProcessPriorityClass]::High } catch { Write-Warning "Could not raise the process priority: $_" }
            if (-not $p.WaitForExit($TimeoutSeconds * 1000)) {
                $p.Kill()
                Write-Warning "[$c] $name, run ${run}: killed after $TimeoutSeconds seconds (see -TimeoutSeconds), no result."
                continue
            }
            if ($p.ExitCode -ne 0 -or -not (Test-Path $file)) {
                Write-Warning "[$c] $name, run ${run}: exit code $($p.ExitCode), no result."
                continue
            }
            $measured = Read-MeasureFile $file
            foreach ($k in $measured.Keys) {
                if ($null -eq $measured[$k]) { continue }
                if (-not $values.ContainsKey($k)) { $values[$k] = @() }
                $values[$k] += $measured[$k]
            }
        }

        $row = [ordered]@{ 'Case' = $name; 'Config' = $c }
        foreach ($col in @('CPU frame') + @($GpuColumns.Keys)) {
            $row[$col] = if ($values.ContainsKey($col)) { [math]::Round((Get-Median $values[$col]), 2) } else { $null }
        }
        $rows += [pscustomobject]$row
    }
}

# --- Report ---

$columns = @('Case', 'Config', 'CPU frame') + @($GpuColumns.Keys)
$rows | Select-Object $columns | Export-Csv "$OutDir/results.csv" -NoTypeInformation

$cpu = (Get-CimInstance Win32_Processor | Select-Object -First 1).Name.Trim()
$gpus = (Get-CimInstance Win32_VideoController | ForEach-Object { $_.Name }) -join ', '
$commit = git -C $RepoRoot log -1 --format='%h %s'

$md = @()
$md += "# RenderStressTest results"
$md += ""
$md += "- Date: $(Get-Date -Format 'yyyy-MM-dd HH:mm')"
$md += "- Commit: $commit"
$md += "- CPU: $cpu"
$md += "- GPUs: $gpus$(if ($Gpu -ne '') { " (selected: $Gpu)" })"
$md += "- Renderer: $(if ($Renderer -ne '') { $Renderer } else { 'build default' })"
$md += "- Frames per run: $Frames after $Warmup warm-up$(if ($XStat) { ' (with -xstat timers)' }), runs per case: $Runs$(if ($Runs -gt 1) { ' (median)' })"
$md += ""
$md += "All times in ms. Shipping has no profiling, so only the CPU frame time is available there."
$md += ""
$md += "| " + ($columns -join ' | ') + " |"
$md += "|" + (($columns | ForEach-Object { if ($_ -in @('Case', 'Config')) { '---' } else { '---:' } }) -join '|') + "|"
foreach ($r in $rows) {
    $cells = foreach ($col in $columns) {
        $v = $r.$col
        if ($null -eq $v) { '' } elseif ($v -is [double]) { $v.ToString('0.00', [Globalization.CultureInfo]::InvariantCulture) } else { $v }
    }
    $md += "| " + ($cells -join ' | ') + " |"
}
$md | Set-Content "$OutDir/results.md" -Encoding utf8

Write-Host ""
$md | ForEach-Object { Write-Host $_ }
Write-Host ""
Write-Host "Results and raw measurements: $OutDir" -ForegroundColor Green
