#requires -Version 5.1
<#
.SYNOPSIS
    Autentica no GitHub (se necessario), cria/atualiza o repositorio haruzitz/LeonidaAlive,
    envia a branch main, a tag v<version> do mod.json e publica o Release ZIP + SHA256SUMS.txt.
#>
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
Push-Location $Root

$ModJson = Get-Content -LiteralPath (Join-Path $Root "mod.json") -Raw | ConvertFrom-Json
$Ver = $ModJson.version
if (-not $Ver) { $Ver = "1.2.0" }
$Tag = "v$Ver"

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

    Write-Output "Enviando tag $Tag..."
    Invoke-NativeChecked -Exe "git" -CmdArgs @("push", "origin", $Tag) -Label "git push tag $Tag"

    $zip = Join-Path $Root "dist\LeonidaAlive-v$Ver.zip"
    $sums = Join-Path $Root "dist\SHA256SUMS.txt"
    if ((Test-Path -LiteralPath $zip) -and (Test-Path -LiteralPath $sums)) {
        if (-not (Test-GhCommand -GhExe $gh.Source -GhArgs @("release", "view", $Tag, "--repo", "haruzitz/LeonidaAlive"))) {
            Write-Output "Publicando GitHub Release $Tag com o pacote compilado..."
            Invoke-NativeChecked -Exe $gh.Source -CmdArgs @(
                "release", "create", $Tag, $zip, $sums,
                "--repo", "haruzitz/LeonidaAlive",
                "--title", "Leonida Alive $Tag",
                "--notes", "Leonida Alive $Tag para GTA VI 1.0.2.1 (VISE 0.6+/0.7+ & ViceHook): correcao do crash 0xC0000005 em natives, HUD transparente Win32 GDI+ com VU meter e preview de alvo (funciona com enable_overlay=false), menu escuro e teclado via ui_kit.luau, tabela real de 1.492 peds com selecao por cone de camera, Gemini 3.8 TTS anti-mudo, fix de reasoning na Groq, anti-spam worldsim (90-180s) e payload < 8 KB."
            ) -Label "gh release create"
        }
    }

    Write-Output "`nPublicado com sucesso: https://github.com/haruzitz/LeonidaAlive"
} finally {
    Pop-Location
}
