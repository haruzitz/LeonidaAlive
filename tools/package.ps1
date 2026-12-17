#requires -Version 5.1
<#
.SYNOPSIS
    Prepara locais, valida ausencia de xinput1_4.dll e gera dist/LeonidaAlive-v1.0.0.zip + SHA256SUMS.txt.
#>
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.IO.Compression.FileSystem

$Root = Split-Path -Parent $PSScriptRoot
$BinDir = Join-Path $Root "src\bin"
$LocalesDst = Join-Path $BinDir "plugins\LeonidaAlive\locales"
$DistDir = Join-Path $Root "dist"
$StageDir = Join-Path $Root "build\pkg_stage"

# Guard: NEVER ship xinput1_4.dll
$BadProxy = Get-ChildItem -LiteralPath $BinDir -Recurse -Filter "xinput1_4.dll" -ErrorAction SilentlyContinue
if ($BadProxy) {
    throw "PROIBIDO: xinput1_4.dll encontrado em src/bin!"
}

New-Item -ItemType Directory -Force -Path $LocalesDst, $DistDir | Out-Null
Copy-Item -Force (Join-Path $Root "locales\*.json") $LocalesDst

if (Test-Path -LiteralPath $StageDir) { Remove-Item -Recurse -Force -LiteralPath $StageDir }
New-Item -ItemType Directory -Force -Path (Join-Path $StageDir "bin"), (Join-Path $StageDir "docs") | Out-Null

Copy-Item -Force (Join-Path $Root "mod.json") $StageDir
Copy-Item -Force (Join-Path $Root "README.md") $StageDir
Copy-Item -Force (Join-Path $Root "docs\*.md") (Join-Path $StageDir "docs")
Copy-Item -Recurse -Force (Join-Path $BinDir "*") (Join-Path $StageDir "bin")

$ZipPath = Join-Path $DistDir "LeonidaAlive-v1.0.0.zip"
if (Test-Path -LiteralPath $ZipPath) { Remove-Item -Force -LiteralPath $ZipPath }
[System.IO.Compression.ZipFile]::CreateFromDirectory($StageDir, $ZipPath, [System.IO.Compression.CompressionLevel]::Optimal, $false)

# Verify ZIP contents
$z = [System.IO.Compression.ZipFile]::OpenRead($ZipPath)
try {
    $entries = @($z.Entries | ForEach-Object { $_.FullName })
    if ($entries -match 'xinput1_4\.dll') {
        throw "ERRO CRITICO: xinput1_4.dll presente no pacote ZIP!"
    }
    Write-Output ("Pacote gerado: {0} ({1} entradas)" -f $ZipPath, $entries.Count)
} finally {
    $z.Dispose()
}

$hash = (Get-FileHash -LiteralPath $ZipPath -Algorithm SHA256).Hash.ToLower()
Set-Content -LiteralPath (Join-Path $DistDir "SHA256SUMS.txt") -Value ("{0}  LeonidaAlive-v1.0.0.zip" -f $hash) -Encoding ASCII
Write-Output ("SHA256: {0}" -f $hash)
