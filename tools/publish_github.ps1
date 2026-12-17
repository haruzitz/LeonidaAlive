#requires -Version 5.1
<#
.SYNOPSIS
    Autentica no GitHub (se necessario), cria o repositorio haruzitz/LeonidaAlive,
    envia a branch main, a tag v1.0.0 e publica o Release ZIP + SHA256SUMS.txt.
#>
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
Push-Location $Root

function Test-GhCommand {
    param(
        [string]$GhExe,
        [string[]]$GhArgs
    )
    $prev = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        & $GhExe @GhArgs 2>&1 | Out-Null
        return ($LASTEXITCODE -eq 0)
    } finally {
        $ErrorActionPreference = $prev
    }
}

function Invoke-NativeChecked {
    param(
        [string]$Exe,
        [string[]]$CmdArgs,
        [string]$Label
    )
    $prev = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        & $Exe @CmdArgs
        if ($LASTEXITCODE -ne 0) {
            throw "$Label falhou com codigo $LASTEXITCODE"
        }
    } finally {
        $ErrorActionPreference = $prev
    }
}

try {
    $gh = Get-Command gh -ErrorAction SilentlyContinue
    if (-not $gh) {
        throw "GitHub CLI (gh) nao encontrado no PATH."
    }

    if (-not (Test-GhCommand -GhExe $gh.Source -GhArgs @("auth", "status"))) {
        Write-Output "Abrindo login oficial do GitHub no navegador..."
        Invoke-NativeChecked -Exe $gh.Source -CmdArgs @("auth", "login", "--hostname", "github.com", "--git-protocol", "https", "--web") -Label "gh auth login"
    }

    if (-not (Test-GhCommand -GhExe $gh.Source -GhArgs @("repo", "view", "haruzitz/LeonidaAlive"))) {
        Write-Output "Criando repositorio publico haruzitz/LeonidaAlive..."
        Invoke-NativeChecked -Exe $gh.Source -CmdArgs @(
            "repo", "create", "haruzitz/LeonidaAlive",
            "--public",
            "--description", "Mundo Vivo & NPCs com IA para GTA VI (1.0.2.1 / VISE & ViceHook)"
        ) -Label "gh repo create"
    }

    Write-Output "Enviando branch main para origin..."
    Invoke-NativeChecked -Exe "git" -CmdArgs @("push", "-u", "origin", "main") -Label "git push main"

    Write-Output "Enviando tag v1.0.0..."
    Invoke-NativeChecked -Exe "git" -CmdArgs @("push", "origin", "v1.0.0") -Label "git push tag v1.0.0"

    $zip = Join-Path $Root "dist\LeonidaAlive-v1.0.0.zip"
    $sums = Join-Path $Root "dist\SHA256SUMS.txt"
    if ((Test-Path -LiteralPath $zip) -and (Test-Path -LiteralPath $sums)) {
        if (-not (Test-GhCommand -GhExe $gh.Source -GhArgs @("release", "view", "v1.0.0", "--repo", "haruzitz/LeonidaAlive"))) {
            Write-Output "Publicando GitHub Release v1.0.0 com o pacote compilado..."
            Invoke-NativeChecked -Exe $gh.Source -CmdArgs @(
                "release", "create", "v1.0.0", $zip, $sums,
                "--repo", "haruzitz/LeonidaAlive",
                "--title", "Leonida Alive v1.0.0",
                "--notes", "Release inicial para GTA VI 1.0.2.1 (VISE 0.6+/0.7+ & ViceHook): LeonidaAlive.asi + leonida-daemon.exe (Go) + scripts Luau (< 256 KB) + Dashboard :8787."
            ) -Label "gh release create"
        }
    }

    Write-Output "`nPublicado com sucesso: https://github.com/haruzitz/LeonidaAlive"
} finally {
    Pop-Location
}
