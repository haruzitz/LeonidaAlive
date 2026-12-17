#requires -Version 5.1
<#
.SYNOPSIS
    Valida todos os scripts Luau em src/bin/scripts com o validador oficial VISE 0.7.1
    e garante que cada arquivo tenha tamanho estritamente menor que 256 KB.
#>
param(
    [switch]$Strict,
    [string]$PythonExe = "D:\GTAVI\HaruTools\mcp-env\Scripts\python.exe",
    [string]$ViseBundle = "D:\GTAVI\HaruLauncher\cache\VISE-Runner-Bundle-0.7.1-windows-x64.zip"
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.IO.Compression.FileSystem

$ProjectRoot = Split-Path -Parent $PSScriptRoot
$CacheDir = Join-Path $ProjectRoot ".cache\vise-validator"
$StageScripts = Join-Path $CacheDir "scripts"
$OurScripts = Join-Path $ProjectRoot "src\bin\scripts"

if (-not (Test-Path -LiteralPath $PythonExe -PathType Leaf)) {
    throw "Python nao encontrado em '$PythonExe'."
}
if (-not (Test-Path -LiteralPath $ViseBundle -PathType Leaf)) {
    throw "Bundle VISE 0.7.1 nao encontrado em '$ViseBundle'."
}

# 1. Check strict < 256 KB limit per Luau file
$LuauSourceFiles = @(Get-ChildItem -LiteralPath $OurScripts -Recurse -Filter "*.luau")
if ($LuauSourceFiles.Count -eq 0) {
    throw "Nenhum arquivo .luau encontrado em '$OurScripts'."
}
foreach ($f in $LuauSourceFiles) {
    if ($f.Length -ge 262144) {
        throw ("Script Luau excede o limite de 256 KB: {0} ({1} bytes)" -f $f.FullName, $f.Length)
    }
    Write-Output ("  [OK <256KB] {0} ({1} bytes)" -f $f.Name, $f.Length)
}

# 1b. Check required vise-apps phone PNG icons
foreach ($icon in @("la_social.png", "la_news.png", "la_contacts.png")) {
    $iconPath = Join-Path $OurScripts ("media\" + $icon)
    if (-not (Test-Path -LiteralPath $iconPath -PathType Leaf)) {
        throw "Icone PNG obrigatorio ausente: $iconPath"
    }
    $bytes = [System.IO.File]::ReadAllBytes($iconPath)
    if ($bytes.Length -lt 64 -or $bytes[0] -ne 0x89 -or $bytes[1] -ne 0x50 -or $bytes[2] -ne 0x4E -or $bytes[3] -ne 0x47) {
        throw "Icone PNG invalido: $iconPath"
    }
    Write-Output ("  [OK PNG] media/{0} ({1} bytes)" -f $icon, $bytes.Length)
}

# 2. Extract official VISE 0.7.1 validator assets
if (-not (Test-Path -LiteralPath $CacheDir)) { New-Item -ItemType Directory -Force -Path $CacheDir | Out-Null }
if (Test-Path -LiteralPath $StageScripts) { Remove-Item -Recurse -Force -LiteralPath $StageScripts }
New-Item -ItemType Directory -Force -Path (Join-Path $StageScripts "lib") | Out-Null

$z = [System.IO.Compression.ZipFile]::OpenRead($ViseBundle)
try {
    $Needed = @("tools/validate-luau-scripts.py", "tools/ragetools-pr-patches.json", "profiles/natives.1.0.2.1.json", "sdk/luau/vise.d.luau")
    $ZipRoot = "VISE-Runner-Bundle-0.7.1-windows-x64/"
    foreach ($rel in $Needed) {
        $entry = $z.GetEntry($ZipRoot + $rel)
        if ($null -eq $entry) { throw "Entrada ausente no bundle: $rel" }
        $dst = Join-Path $CacheDir ($rel -replace '/', '\')
        $p = Split-Path -Parent $dst
        if (-not (Test-Path $p)) { New-Item -ItemType Directory -Force -Path $p | Out-Null }
        $s = $entry.Open()
        $fs = [System.IO.File]::Create($dst)
        try { $s.CopyTo($fs) } finally { $fs.Dispose(); $s.Dispose() }
    }
    foreach ($entry in $z.Entries) {
        if ($entry.FullName.StartsWith($ZipRoot + "scripts/lib/ui_kit") -and $entry.Name -ne "") {
            $rel = $entry.FullName.Substring($ZipRoot.Length)
            $dst = Join-Path $CacheDir ($rel -replace '/', '\')
            $p = Split-Path -Parent $dst
            if (-not (Test-Path $p)) { New-Item -ItemType Directory -Force -Path $p | Out-Null }
            $s = $entry.Open()
            $fs = [System.IO.File]::Create($dst)
            try { $s.CopyTo($fs) } finally { $fs.Dispose(); $s.Dispose() }
        }
    }
} finally {
    $z.Dispose()
}

Copy-Item -Recurse -Force (Join-Path $OurScripts "*") $StageScripts
$LuauFiles = @($LuauSourceFiles | ForEach-Object {
    $relFromOur = $_.FullName.Substring($OurScripts.Length).TrimStart('\', '/')
    Join-Path $StageScripts $relFromOur
})
$ValidatorPy = Join-Path $CacheDir "tools\validate-luau-scripts.py"
$ArgsList = @($ValidatorPy) + $LuauFiles + @("--check")
if ($Strict) { $ArgsList += "--strict" }

Write-Output ("Executando validate-luau-scripts.py (VISE 0.7.1) em {0} arquivos .luau..." -f $LuauFiles.Count)
$global:LASTEXITCODE = 0
& $PythonExe @ArgsList
if ($LASTEXITCODE -ne 0) {
    throw "Validacao VISE falhou com codigo $LASTEXITCODE"
}
Write-Output "Validacao VISE concluida sem erros!"
