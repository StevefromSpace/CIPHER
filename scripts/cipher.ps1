# One-command CIPHER launcher: voice loop over `cipher --serve` with the local claude or codex CLI as the frontier model.
# Usage: scripts\cipher.bat [-TextMode] [-Wake] [-MicDevice <number>] [-Frontier auto|claude|codex] [-BuildDir <dir>] [-SttModel small.en]
param(
    [string]$BuildDir = (Join-Path $env:LOCALAPPDATA 'cipher-build-final'),
    [string]$SttModel = 'small.en',
    [switch]$TextMode,
    [switch]$Wake,
    [string]$MicDevice,
    [ValidateSet('auto', 'claude', 'codex')]
    [string]$Frontier = 'auto'  # only used when the preset cipher.conf is first created
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$cipherHome = Join-Path $env:USERPROFILE 'cipher-home'
# Older installs used ~/cipher-jarvis; keep using it if it exists (config, notes, memory live there).
$oldHome = Join-Path $env:USERPROFILE 'cipher-jarvis'
if ((Test-Path $oldHome) -and -not (Test-Path $cipherHome)) { $cipherHome = $oldHome }
# Self-contained layout: a cipher-home folder next to the repo keeps data, build and speech model together.
$top = Split-Path -Parent $root
if (Test-Path (Join-Path $top 'cipher-home')) {
    $cipherHome = Join-Path $top 'cipher-home'
    if (-not $PSBoundParameters.ContainsKey('BuildDir')) { $BuildDir = Join-Path $top 'build' }
    $localStt = Join-Path $cipherHome "models\stt-$SttModel"
    if (Test-Path $localStt) { $SttModel = $localStt }
}

$exe = @((Join-Path $BuildDir 'cipher.exe'), (Join-Path $BuildDir 'Release\cipher.exe')) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1 | ForEach-Object { Get-Item -LiteralPath $_ }
if (-not $exe) { throw "cipher.exe not found under $BuildDir. Build first (scripts\verify.ps1 -BuildDir <dir>) or pass -BuildDir." }
$hasClaude = [bool](Get-Command claude -ErrorAction SilentlyContinue)
$hasCodex = [bool](Get-Command codex -ErrorAction SilentlyContinue)
# No CLI is fine: a new preset then stays fully local (router off).
$preset = $Frontier  # ValidateSet forbids assigning 'none' to $Frontier
if ($Frontier -eq 'auto') { $preset = if ($hasClaude) { 'claude' } elseif ($hasCodex) { 'codex' } else { 'none' } }

New-Item -ItemType Directory -Force -Path $cipherHome, (Join-Path $cipherHome 'notes'), (Join-Path $cipherHome 'files') | Out-Null
$conf = Join-Path $cipherHome 'cipher.conf'
if (-not (Test-Path $conf)) {
    # Local model: the first .gguf in <home>\models runs in-process (the default build includes llama.cpp). No model = frontier-only.
    $gguf = Get-ChildItem -Path (Join-Path $cipherHome 'models') -Filter *.gguf -ErrorAction SilentlyContinue | Select-Object -First 1
    $local = if ($gguf) { @("llama_model_path=$($gguf.FullName -replace '\\', '/')") } else { @() }
    $notes = (Join-Path $cipherHome 'notes') -replace '\\', '/'
    $files = (Join-Path $cipherHome 'files') -replace '\\', '/'
    $mem = (Join-Path $cipherHome 'memory.txt') -replace '\\', '/'
    $usage = (Join-Path $cipherHome 'frontier_usage.txt') -replace '\\', '/'
    $reminders = (Join-Path $cipherHome 'reminders.txt') -replace '\\', '/'
    $appsPath = Join-Path $cipherHome 'apps.txt'
    @(
        'serve_profile=assistant', $(if ($preset -eq 'none') { 'router=off' } else { 'router=on' }),
        "notes_dir=$notes",
        'cipher_abilities=on', "memory_file=$mem", 'memory_deny=share *', "cipher_files_dir=$files",
        "frontier_usage_file=$usage", "cipher_reminders_file=$reminders"
    ) + $(if (Test-Path $appsPath) { @("cipher_apps_file=" + ($appsPath -replace '\\', '/')) } else { @() }) + $local + $(switch ($preset) { 'codex' { 'frontier_transport=codex_cli' } 'claude' { 'frontier_transport=claude_cli'; 'frontier_model=haiku' } }) |
        Set-Content -Path $conf -Encoding ascii
    Write-Host "[cipher] created $conf"
}

$voiceArgs = @('-m', 'integrations.voice', '--cipher', $exe.FullName, '--config', $conf, '--stt-model', $SttModel)
if ($TextMode) { $voiceArgs += '--text-mode' }
if ($Wake) { $voiceArgs += '--wake' }
if ($MicDevice) { $voiceArgs += @('--mic-device', $MicDevice) }
$voice = Join-Path $cipherHome 'voices\en_US-lessac-medium.onnx'
if (Test-Path $voice) { $voiceArgs += @('--piper-model', $voice) } else { Write-Host '[cipher] no piper voice found; using Windows SAPI' }

Push-Location $root
try { python @voiceArgs } finally { Pop-Location }
