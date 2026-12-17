#requires -Version 5.1
<#
.SYNOPSIS
    Pipeline completo do Leonida Alive:
      1. Go unit tests + build leonida-daemon.exe
      2. C++20 build LeonidaAlive.asi + test_native_core.exe + execucao dos testes
      3. Validacao oficial VISE 0.7.1 + checagem < 256 KB
      4. Smoke test HTTP real do daemon em porta temporaria
      5. Empacotamento ZIP + SHA256SUMS.txt
#>
param([switch]$Strict)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot

$Go = "C:\Program Files\Go\bin\go.exe"
if (-not (Test-Path $Go)) {
    $cmd = Get-Command go -ErrorAction SilentlyContinue
    if ($cmd) { $Go = $cmd.Source } else { throw "Go nao encontrado." }
}
$Zig = (Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Filter "zig.exe" -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName)
if (-not $Zig) {
    $cmd = Get-Command zig -ErrorAction SilentlyContinue
    if ($cmd) { $Zig = $cmd.Source } else { throw "Zig nao encontrado." }
}

Write-Output "=== [1/5] Go Daemon Tests & Build ==="
Push-Location (Join-Path $Root "daemon")
try {
    & $Go test -v ./...
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    New-Item -ItemType Directory -Force (Join-Path $Root "src\bin\plugins\LeonidaAlive") | Out-Null
    & $Go build -ldflags="-s -w" -o (Join-Path $Root "src\bin\plugins\LeonidaAlive\leonida-daemon.exe") .\cmd\leonida-daemon
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} finally {
    Pop-Location
}

Write-Output "`n=== [2/5] C++20 ASI Build & Unit Tests ==="
New-Item -ItemType Directory -Force (Join-Path $Root "build"), (Join-Path $Root "src\bin\plugins") | Out-Null
$Inc1 = Join-Path $Root "native-asi\include"
$Inc2 = Join-Path $Root "native-asi\src"
$Inc3 = Join-Path $Root "native-asi\third_party"

$AsiSrc = @(
    (Join-Path $Root "native-asi\src\logger.cpp"),
    (Join-Path $Root "native-asi\src\vision_capture.cpp"),
    (Join-Path $Root "native-asi\src\ipc_client.cpp"),
    (Join-Path $Root "native-asi\src\lipsync.cpp"),
    (Join-Path $Root "native-asi\src\spatial_audio.cpp"),
    (Join-Path $Root "native-asi\src\world_scanner.cpp"),
    (Join-Path $Root "native-asi\src\npc_actions.cpp"),
    (Join-Path $Root "native-asi\src\hud_overlay.cpp"),
    (Join-Path $Root "native-asi\src\win32_gdi_overlay.cpp"),
    (Join-Path $Root "native-asi\src\plugin_main.cpp")
)
& $Zig c++ -target x86_64-windows-gnu -std=c++20 -O2 -shared "-I$Inc1" "-I$Inc2" "-I$Inc3" @AsiSrc -lwinmm -lgdiplus -lgdi32 -luser32 -lole32 -o (Join-Path $Root "build\LeonidaAlive.dll")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Copy-Item -Force (Join-Path $Root "build\LeonidaAlive.dll") (Join-Path $Root "src\bin\plugins\LeonidaAlive.asi")

$TestSrc = @(
    (Join-Path $Root "native-asi\src\logger.cpp"),
    (Join-Path $Root "native-asi\src\vision_capture.cpp"),
    (Join-Path $Root "native-asi\src\lipsync.cpp"),
    (Join-Path $Root "native-asi\src\spatial_audio.cpp"),
    (Join-Path $Root "native-asi\src\world_scanner.cpp"),
    (Join-Path $Root "native-asi\src\npc_actions.cpp"),
    (Join-Path $Root "native-asi\src\hud_overlay.cpp"),
    (Join-Path $Root "native-asi\tests\test_native_core.cpp")
)
& $Zig c++ -target x86_64-windows-gnu -std=c++20 -O2 "-I$Inc1" "-I$Inc2" "-I$Inc3" @TestSrc -lwinmm -lgdiplus -lgdi32 -luser32 -lole32 -o (Join-Path $Root "build\test_native_core.exe")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $Root "build\test_native_core.exe")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Output "`n=== [3/5] Validacao Oficial VISE 0.7.1 + Limite < 256 KB ==="
& (Join-Path $PSScriptRoot "validate.ps1") -Strict:$Strict
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Output "`n=== [4/5] Smoke Test HTTP do Daemon ==="
$SmokeDir = Join-Path $Root "build\smoke_data"
if (Test-Path -LiteralPath $SmokeDir) { Remove-Item -Recurse -Force -LiteralPath $SmokeDir }
New-Item -ItemType Directory -Force -Path $SmokeDir | Out-Null

$DaemonExe = Join-Path $Root "src\bin\plugins\LeonidaAlive\leonida-daemon.exe"
$LocalesDir = Join-Path $Root "locales"
$proc = Start-Process -FilePath $DaemonExe -ArgumentList @(
    "--port", "18787",
    "--data-dir", $SmokeDir,
    "--locales-dir", $LocalesDir,
    "--pipe", "\\.\pipe\LeonidaAliveSmokeIPC"
) -PassThru -WindowStyle Hidden

try {
    Start-Sleep -Milliseconds 900
    $endpoints = @("/", "/api/health", "/api/config", "/api/keys", "/api/providers/edge_tts/models", "/api/voices", "/api/npcs", "/api/world/feed", "/api/world/news", "/api/world/gossip")
    foreach ($ep in $endpoints) {
        $resp = Invoke-WebRequest -Uri ("http://127.0.0.1:18787" + $ep) -UseBasicParsing -TimeoutSec 5
        if ($resp.StatusCode -ne 200) {
            throw ("Smoke test falhou em {0}: status {1}" -f $ep, $resp.StatusCode)
        }
        if ($ep -eq "/api/health" -and ($resp.Content -notmatch '"version"\s*:\s*"1\.3\.0"')) {
            throw ("Smoke test /api/health nao reportou version 1.3.0: {0}" -f $resp.Content)
        }
        Write-Output ("  [HTTP 200] {0} ({1} bytes)" -f $ep, $resp.Content.Length)
    }
} finally {
    if ($proc -and -not $proc.HasExited) {
        Stop-Process -Id $proc.Id -Force
    }
    if (Test-Path -LiteralPath $SmokeDir) { Remove-Item -Recurse -Force -LiteralPath $SmokeDir -ErrorAction SilentlyContinue }
}

Write-Output "`n=== [5/5] Empacotamento ZIP + SHA256 ==="
& (Join-Path $PSScriptRoot "package.ps1")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Output "`nBuild completo Leonida Alive concluido com sucesso!"
