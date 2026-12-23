param(
    [string]$FixApkPath  = "",
    [string]$DataApkPath = "",
    [string]$OutDir      = ""
)

$ErrorActionPreference = "Stop"
$ProjectRoot = Split-Path -Parent $PSScriptRoot
$TempDir     = Join-Path $ProjectRoot "temp"
if (!(Test-Path $TempDir)) { New-Item -ItemType Directory -Path $TempDir -Force | Out-Null }
$env:TEMP = $TempDir
$env:TMP  = $TempDir

if ([string]::IsNullOrWhiteSpace($OutDir)) {
    $OutDir = Join-Path $ProjectRoot "megabonk_nx"
}
if ([string]::IsNullOrWhiteSpace($FixApkPath)) {
    $c = Join-Path $ProjectRoot "OpenBonk 0.1.45.apk"
    if (Test-Path -LiteralPath $c) { $FixApkPath = $c }
    else { throw "Provide -FixApkPath pointing to 'OpenBonk 0.1.45.apk' (from martin2844/OpenBonk Releases)." }
}
if ([string]::IsNullOrWhiteSpace($DataApkPath)) {
    $c = Join-Path $ProjectRoot "OpenBonk-v0.1.37-beta-full-apkvision.apk"
    if (Test-Path -LiteralPath $c) { $DataApkPath = $c }
    else { throw "Provide -DataApkPath pointing to 'OpenBonk-v0.1.37-beta-full-apkvision.apk' (from APKVision)." }
}

if (!(Test-Path -LiteralPath $FixApkPath))  { throw "Fix APK not found: $FixApkPath" }
if (!(Test-Path -LiteralPath $DataApkPath)) { throw "Data APK not found: $DataApkPath" }

foreach ($sub in @("", "logs", "files", "cache", "obb", "shader_cache", "assets")) {
    $p = if ($sub) { Join-Path $OutDir $sub } else { $OutDir }
    if (!(Test-Path $p)) { New-Item -ItemType Directory -Path $p -Force | Out-Null }
}

$nroSrc = Join-Path $TempDir "megabonk_nx.nro"
if (Test-Path -LiteralPath $nroSrc) {
    Copy-Item -LiteralPath $nroSrc -Destination (Join-Path $OutDir "megabonk_nx.nro") -Force
    Write-Host "[stage] Copied megabonk_nx.nro"
} else {
    Write-Warning "temp/megabonk_nx.nro not built yet. Run .\tools\build.ps1 first."
}

$cfgDst = Join-Path $OutDir "config.txt"
if (!(Test-Path -LiteralPath $cfgDst)) {
    Copy-Item -LiteralPath (Join-Path $ProjectRoot "config.txt.example") -Destination $cfgDst -Force
    Write-Host "[stage] Copied default config.txt"
}

Write-Host "[stage] Extracting 0.1.45 runtime libs + assets (excluding launcher diagnostic/migrations bloat)..."
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zFix = [System.IO.Compression.ZipFile]::OpenRead($FixApkPath)
try {
    $libs = @("libunity.so", "libil2cpp.so", "libmegabonk_lua.so")
    foreach ($lib in $libs) {
        $entry = $zFix.GetEntry("lib/arm64-v8a/$lib")
        if (!$entry) { throw "Missing lib/arm64-v8a/$lib in $FixApkPath" }
        $dst = Join-Path $OutDir $lib
        [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $dst, $true)
        Write-Host ("[stage]   {0} ({1:N0} B)" -f $lib, $entry.Length)
    }

    $assetCount = 0
    foreach ($e in $zFix.Entries) {
        if (!$e.FullName.StartsWith("assets/")) { continue }
        if ($e.FullName.StartsWith("assets/dexopt/")) { continue }
        if ($e.FullName.StartsWith("assets/openbonk-diagnostic/")) { continue }
        if ($e.FullName.StartsWith("assets/openbonk-migrations/")) { continue }
        if ($e.FullName.EndsWith("/")) { continue }
        $rel = $e.FullName.Replace('/', [System.IO.Path]::DirectorySeparatorChar)
        $dst = Join-Path $OutDir $rel
        $parent = Split-Path -Parent $dst
        if (!(Test-Path $parent)) { New-Item -ItemType Directory -Path $parent -Force | Out-Null }
        [System.IO.Compression.ZipFileExtensions]::ExtractToFile($e, $dst, $true)
        $assetCount++
    }
    Write-Host "[stage] Extracted $assetCount asset files from OpenBonk 0.1.45.apk"

    # Enable Unity 2023.2 multi-threaded GLES3 rendering (gfx-disable-mt-rendering=0,
    # gfx-threading-mode=1, gfx-enable-gfx-jobs=1) and gc-max-time-slice=3.
    $bcPath = Join-Path $OutDir "assets\bin\Data\boot.config"
    if (Test-Path -LiteralPath $bcPath) {
        $bc = @(
            "gfx-disable-mt-rendering=0"
            "gfx-threading-mode=1"
            "gfx-enable-gfx-jobs=1"
            "wait-for-native-debugger=0"
            "hdr-display-enabled=0"
            "gc-max-time-slice=3"
            "androidStartInFullscreen=1"
            "androidRenderOutsideSafeArea=1"
            "build-guid=66ac488dc61f4a73a393114e8d6d5a80"
            "background-job-worker-count=4"
        ) -join "`n"
        [System.IO.File]::WriteAllText($bcPath, $bc + "`n", (New-Object System.Text.UTF8Encoding($false)))
    }

    # Build pure STORED (method 0) base.apk required by Unity 2023.2 ApkAddCentralDirectory.
    # Note: .NET Framework ZipArchive CompressionLevel.NoCompression still emits method 8 (DEFLATE).
    $baseApkDst = Join-Path $OutDir "base.apk"
    if (Test-Path -LiteralPath $baseApkDst) { Remove-Item -LiteralPath $baseApkDst -Force }
    $pyCode = @"
import zipfile, sys
fix_apk, bc_path, dst_apk = sys.argv[1], sys.argv[2], sys.argv[3]
bc_bytes = open(bc_path, 'rb').read()
skip = ('assets/dexopt/', 'assets/openbonk-diagnostic/', 'assets/openbonk-migrations/')
with zipfile.ZipFile(fix_apk, 'r') as zin, zipfile.ZipFile(dst_apk, 'w', compression=zipfile.ZIP_STORED) as zout:
    for info in zin.infolist():
        n = info.filename
        if not n.startswith('assets/') or n.endswith('/') or any(n.startswith(p) for p in skip):
            continue
        data = bc_bytes if n == 'assets/bin/Data/boot.config' else zin.read(n)
        zi = zipfile.ZipInfo(n, date_time=info.date_time)
        zi.compress_type = zipfile.ZIP_STORED
        zout.writestr(zi, data, compress_type=zipfile.ZIP_STORED)
"@
    python -c $pyCode $FixApkPath $bcPath $baseApkDst
    if ($LASTEXITCODE -ne 0) { throw "Python ZIP_STORED base.apk build failed" }
    $baseMB = [math]::Round((Get-Item $baseApkDst).Length / 1MB, 2)
    Write-Host "[stage] Built pure ZIP_STORED base.apk ($baseMB MB)"
} finally {
    $zFix.Dispose()
}

Write-Host "[stage] Extracting OBB from v0.1.37 APKVision APK..."
$obbEntryName = "assets/main.39.com.megabonk.nativeport.splittest.obb"
$obbDst = Join-Path $OutDir "obb\main.39.com.megabonk.nativeport.splittest.obb"
$expectedSha = "5e57197c6ed213095b3dc66fb518b9d1cfd6318d8961baed50a7a187383e445d"

$zData = [System.IO.Compression.ZipFile]::OpenRead($DataApkPath)
try {
    $eObb = $zData.GetEntry($obbEntryName)
    if (!$eObb) { throw "Missing $obbEntryName in $DataApkPath" }
    [System.IO.Compression.ZipFileExtensions]::ExtractToFile($eObb, $obbDst, $true)
} finally {
    $zData.Dispose()
}

$actualSha = (Get-FileHash -LiteralPath $obbDst -Algorithm SHA256).Hash.ToLowerInvariant()
if ($actualSha -ne $expectedSha) {
    throw "OBB SHA-256 mismatch! Expected $expectedSha, got $actualSha"
}
$obbMB = [math]::Round((Get-Item $obbDst).Length / 1MB, 2)
Write-Host "[stage] Verified OBB: $obbDst ($obbMB MB, SHA-256 OK)"
Write-Host "[stage] DONE! Copy '$OutDir' to sdmc:/switch/megabonk_nx/ and launch via Title Override (hold R)."
