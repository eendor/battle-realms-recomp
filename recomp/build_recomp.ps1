# Compile the recompiled image and runtime into a static library for arm64-v8a.
param(
    [string]$Ndk = '.cache/android-ndk-r28c',
    [string]$Src = 'build/recomp/src',
    [string]$Obj = 'build/recomp/obj',
    [string]$Lib = 'build/recomp/librecomp.a',
    [int]$Jobs = [Environment]::ProcessorCount,
    [string]$Opt = '-O1',
    # DLLs recompiled as guest code: NAME=ORIGINAL_FILE. Each is lifted into
    # build/recomp/modules/<name without .dll>/ (image.json and src/), and the
    # original file is what the device loads, identified by its CRC.
    [string[]]$Modules = @('steam_api.dll=../steam_api.dll'),
    [switch]$Force
)

$ErrorActionPreference = 'Stop'
$clang = Join-Path $Ndk 'toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe'
$ar    = Join-Path $Ndk 'toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-ar.exe'
foreach ($tool in @($clang, $ar)) {
    if (-not (Test-Path $tool)) { throw "missing toolchain component: $tool" }
}

New-Item -ItemType Directory -Force -Path $Obj | Out-Null

# Android's Unicode functions do not return Win32 CT_CTYPE1/2/3 masks.
# Build a compact lookup from the Windows host alongside the other generated C.
$nlsGenerator = Join-Path $PSScriptRoot 'gen_nls.py'
$nlsTable = Join-Path $Src 'recomp_nls_data.c'
if (-not (Test-Path $nlsTable) -or
    (Get-Item $nlsGenerator).LastWriteTimeUtc -gt (Get-Item $nlsTable).LastWriteTimeUtc) {
    & python $nlsGenerator $nlsTable
    if ($LASTEXITCODE -ne 0) { throw 'could not generate Win32 NLS masks' }
}

# The merged tables span the executable and every guest module:
#   recomp_functions.h / recomp_dispatch.c  every lifted entry and wrapper, so
#       an indirect call resolves whichever image the target lives in;
#   recomp_imports.h / _stub.c / recomp_exports.c  the union of all images'
#       imports, minus those served by a guest module;
#   recomp_modules.c  the module table and the static bindings into modules.
# They are regenerated on every build. Each generator rewrites a file only when
# its content changes, so unchanged tables keep their timestamps and nothing
# downstream recompiles.
$imageJson = Join-Path (Split-Path $Src -Parent) 'game.json'
$emittedEntries = Join-Path $Src 'emitted_entries.json'
$moduleRoot = Join-Path (Split-Path $Src -Parent) 'modules'
$dispatchArgs = @()
$importArgs = @()
$moduleArgs = @()
$moduleSources = @()
foreach ($spec in $Modules) {
    $name, $file = $spec -split '=', 2
    if (-not $file -or -not (Test-Path $file)) { throw "guest module $name`: original file '$file' not found" }
    $dir = Join-Path $moduleRoot ([IO.Path]::GetFileNameWithoutExtension($name))
    $moduleImage = Join-Path $dir 'image.json'
    $moduleSrc = Join-Path $dir 'src'
    $moduleEntries = Join-Path $moduleSrc 'emitted_entries.json'
    foreach ($required in @($moduleImage, $moduleEntries)) {
        if (-not (Test-Path $required)) { throw "guest module $name is not lifted: missing $required" }
    }
    $dispatchArgs += @('--module', $moduleImage, $moduleEntries)
    $importArgs += @('--module', $moduleImage, '--guest-module', $name)
    $moduleArgs += @('--module', $name, $moduleImage, $file)
    $moduleSources += Get-ChildItem -Path $moduleSrc -Filter '*.c' | ForEach-Object { $_.FullName }
}
& python -I (Join-Path $PSScriptRoot 'gen_dispatch.py') $imageJson $Src --entries $emittedEntries @dispatchArgs
if ($LASTEXITCODE -ne 0) { throw 'could not generate the dispatch table' }
$importReport = & python -I (Join-Path $PSScriptRoot 'gen_imports.py') $imageJson $Src @importArgs
if ($LASTEXITCODE -ne 0) { $importReport; throw 'could not generate the import tables' }
$importReport | Select-Object -First 2
& python -I (Join-Path $PSScriptRoot 'gen_modules.py') $Src --exe $imageJson @moduleArgs
if ($LASTEXITCODE -ne 0) { throw 'could not generate the guest module table' }

# -O1 is deliberate. The generated bodies are enormous straight-line functions
# with a label per guest instruction; -O2 and above spend disproportionate time
# on them for little gain, and -O0 leaves every Cpu field access as a memory
# round trip.
$flags = @(
    '--target=aarch64-linux-android24'
    $Opt
    '-fno-strict-aliasing'   # the guest aliases its own memory freely
    '-fwrapv'                # guest arithmetic is defined to wrap
    '-Wno-unused-label'      # one label per guest instruction, most unused
    '-Wno-unused-variable'
    '-Wno-unused-but-set-variable'
    '-ffunction-sections'
    '-fdata-sections'
    "-I$Src"
    '-Irecomp/runtime'
)

$sources = @()
$sources += Get-ChildItem -Path $Src -Filter '*.c' | ForEach-Object { $_.FullName }
$sources += $moduleSources
$sources += Get-ChildItem -Path 'recomp/runtime' -Filter '*.c' | ForEach-Object { $_.FullName }
$duplicates = $sources | Group-Object { [IO.Path]::GetFileNameWithoutExtension($_) } | Where-Object Count -gt 1
if ($duplicates) { throw "object name collision: $($duplicates.Name -join ', ')" }

# Skip translation units whose object is newer than the source and the headers
# it depends on. Rebuilding all 70 units costs about eight minutes, most of it
# in a few very large shards, so fixing one shard should not pay for the rest.
# Runtime units depend on every runtime header. Generated shards depend on the
# headers that shape their code (recomp_runtime.h, x86_state.h); the generated
# prototype list is excluded because it changes on every lift and a shard that
# references a new function has itself changed.
function Get-NewestStamp($items) {
    ($items | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1).LastWriteTimeUtc
}
$runtimeDir = (Resolve-Path 'recomp/runtime').Path
$runtimeHeaders = Get-ChildItem -Path $runtimeDir -Filter '*.h'
$runtimeHeaderStamp = Get-NewestStamp $runtimeHeaders
$shardHeaderStamp = Get-NewestStamp ($runtimeHeaders | Where-Object { $_.Name -in @('recomp_runtime.h', 'x86_state.h') })

$pending = @()
$skipped = 0
foreach ($source in $sources) {
    $object = Join-Path $Obj ([IO.Path]::GetFileNameWithoutExtension($source) + '.o')
    $sourceItem = Get-Item $source
    $stamp = $sourceItem.LastWriteTimeUtc
    $headerStamp = if ($sourceItem.DirectoryName -eq $runtimeDir) { $runtimeHeaderStamp } else { $shardHeaderStamp }
    if ($headerStamp -gt $stamp) { $stamp = $headerStamp }
    if (-not $Force -and (Test-Path $object) -and
        (Get-Item $object).LastWriteTimeUtc -gt $stamp) {
        $skipped++
        continue
    }
    $pending += $source
}
if ($skipped) { Write-Host "up to date: $skipped" }

Write-Host "compiling $($pending.Count) translation units with $Jobs jobs"
$sw = [Diagnostics.Stopwatch]::StartNew()

$results = $pending | ForEach-Object -ThrottleLimit $Jobs -Parallel {
    $source = $_
    $name = [IO.Path]::GetFileNameWithoutExtension($source)
    $object = Join-Path $using:Obj "$name.o"
    $output = & $using:clang @($using:flags) -c $source -o $object 2>&1
    [pscustomobject]@{
        Name   = $name
        Object = $object
        Code   = $LASTEXITCODE
        Output = ($output | Out-String)
    }
}

$sw.Stop()
$failed = $results | Where-Object Code -ne 0
foreach ($failure in $failed) {
    Write-Host "FAILED $($failure.Name)" -ForegroundColor Red
    Write-Host $failure.Output
}
Write-Host ("compiled {0}/{1} in {2:N1} s" -f (@($results).Count - @($failed).Count), @($results).Count, $sw.Elapsed.TotalSeconds)
if ($failed) { throw "$(@($failed).Count) translation units failed" }

if (Test-Path $Lib) { Remove-Item $Lib }
& $ar rcs $Lib (Get-ChildItem -Path $Obj -Filter '*.o' | ForEach-Object { $_.FullName })
Write-Host ("archive: {0}  ({1:N1} MB)" -f $Lib, ((Get-Item $Lib).Length / 1MB))
