#requires -Version 5.1
<#
.SYNOPSIS
    Autentica no GitHub (se necessario), cria o repositorio haruzitz/LeonidaAlive,
    envia a branch main, a tag v1.0.0 e publica o Release ZIP + SHA256SUMS.txt.
#>
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
Push-Location $Root

try {
    $gh = Get-Command gh -ErrorAction SilentlyContinue
    if (-not $gh) {
        throw "GitHub CLI (gh) nao encontrado no PATH."
    }

    & $gh.Source auth status 2>$null
    if ($LASTEXITCODE -ne 0) {
        Write-Output "Abrindo login oficial do GitHub no navegador..."
        & $gh.Source auth login --hostname github.com --git-protocol https --web
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }

    & $gh.Source repo view haruzitz/LeonidaAlive 2>$null
    if ($LASTEXITCODE -ne 0) {
        Write-Output "Criando repositorio publico haruzitz/LeonidaAlive e enviando main..."
        & $gh.Source repo create haruzitz/LeonidaAlive `
            --public `
            --description "Mundo Vivo & NPCs com IA para GTA VI (1.0.2.1 / VISE & ViceHook)" `
            --source . `
            --remote origin `
            --push
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    } else {
        Write-Output "Repositorio ja existe; enviando main..."
        git push -u origin main
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }

    Write-Output "Enviando tag v1.0.0..."
    git push origin v1.0.0
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    $zip = Join-Path $Root "dist\LeonidaAlive-v1.0.0.zip"
    $sums = Join-Path $Root "dist\SHA256SUMS.txt"
    if ((Test-Path -LiteralPath $zip) -and (Test-Path -LiteralPath $sums)) {
        & $gh.Source release view v1.0.0 --repo haruzitz/LeonidaAlive 2>$null
        if ($LASTEXITCODE -ne 0) {
            Write-Output "Publicando GitHub Release v1.0.0 com o pacote compilado..."
            & $gh.Source release create v1.0.0 $zip $sums `
                --repo haruzitz/LeonidaAlive `
                --title "Leonida Alive v1.0.0" `
                --notes "Release inicial para GTA VI 1.0.2.1 (VISE 0.6+/0.7+ & ViceHook): LeonidaAlive.asi + leonida-daemon.exe (Go) + scripts Luau (< 256 KB) + Dashboard :8787."
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        }
    }

    Write-Output "Publicado com sucesso: https://github.com/haruzitz/LeonidaAlive"
} finally {
    Pop-Location
}
