param(
    [switch]$Clean
)
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$Temp = Join-Path $Root "temp"
if (!(Test-Path $Temp)) { New-Item -ItemType Directory -Path $Temp -Force | Out-Null }
$env:TEMP = $Temp
$env:TMP  = $Temp
$env:TMPDIR = $Temp
$env:DEVKITPRO = "/opt/devkitpro"

$bash = "C:\devkitPro\msys2\usr\bin\bash.exe"
if (!(Test-Path $bash)) { throw "MSYS2 bash not found at $bash" }

$posixRoot = [regex]::Replace(($Root -replace '\\', '/'), '^([A-Za-z]):', { '/' + $args[0].Groups[1].Value.ToLower() })
$posixTemp = [regex]::Replace(($Temp -replace '\\', '/'), '^([A-Za-z]):', { '/' + $args[0].Groups[1].Value.ToLower() })
$icon256 = Join-Path $Root "resources\icon_256.jpg"
if (!(Test-Path $icon256)) {
    Write-Host "[build] Generating resources/icon_256.jpg via tools/gen_assets.py..."
    python (Join-Path $PSScriptRoot "gen_assets.py")
    if ($LASTEXITCODE -ne 0) { throw "Asset generation failed with exit code $LASTEXITCODE" }
}

$target = if ($Clean) { "clean all" } else { "all" }
$cmd = "export DEVKITPRO=/opt/devkitpro TMPDIR='$posixTemp' TEMP='$posixTemp' TMP='$posixTemp' PATH=/opt/devkitpro/devkitA64/bin:/opt/devkitpro/tools/bin:/usr/bin:/bin; cd '$posixRoot' && make -j4 $target"

Write-Host "[build] Running make $target (TEMP=$Temp)..."
& $bash -lc $cmd
if ($LASTEXITCODE -ne 0) { throw "Build failed with exit code $LASTEXITCODE" }

$nro = Join-Path $Temp "megabonk_nx.nro"
if (!(Test-Path $nro)) { throw "Expected output missing: $nro" }
$sizeMB = [math]::Round((Get-Item $nro).Length / 1MB, 2)
Write-Host "[build] SUCCESS: $nro ($sizeMB MB)"

# Verify NACP UTF-8 author ("Bánh Mì") and title ("Megabonk") and version ("1.0.2")
$nacp = Join-Path $Temp "megabonk_nx.nacp"
if (Test-Path $nacp) {
    $bytes = [System.IO.File]::ReadAllBytes($nacp)
    $title  = [System.Text.Encoding]::UTF8.GetString($bytes, 0, 64).TrimEnd([char]0)
    $author = [System.Text.Encoding]::UTF8.GetString($bytes, 512, 64).TrimEnd([char]0)
    $ver    = [System.Text.Encoding]::UTF8.GetString($bytes, 0x3060, 16).TrimEnd([char]0)
    Write-Host "[verify] NACP Title='$title' Author='$author' Version='$ver'"
}
