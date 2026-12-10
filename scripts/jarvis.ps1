# One-command Jarvis launcher: voice loop over `cipher --serve` with the local claude CLI as the frontier model.
# Usage: scripts\jarvis.bat [-TextMode] [-Wake] [-MicDevice <number>] [-BuildDir <dir>] [-SttModel small.en]
param(
    [string]$BuildDir = (Join-Path $env:LOCALAPPDATA 'cipher-build-final'),
    [string]$SttModel = 'small.en',
    [switch]$TextMode,
    [switch]$Wake,
    [string]$MicDevice
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$jarvisHome = Join-Path $env:USERPROFILE 'cipher-jarvis'

$exe = Get-ChildItem -Path $BuildDir -Filter cipher.exe -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $exe) { throw "cipher.exe not found under $BuildDir. Build first (scripts\verify.ps1 -BuildDir <dir>) or pass -BuildDir." }
if (-not (Get-Command claude -ErrorAction SilentlyContinue)) { throw "'claude' is not on PATH. Install the Claude CLI and log in once." }

New-Item -ItemType Directory -Force -Path $jarvisHome, (Join-Path $jarvisHome 'notes'), (Join-Path $jarvisHome 'files') | Out-Null
$conf = Join-Path $jarvisHome 'cipher.conf'
if (-not (Test-Path $conf)) {
    # Frontier-only preset: Ollama is not required (the router falls back to the frontier when it is down).
    $notes = (Join-Path $jarvisHome 'notes') -replace '\\', '/'
    $files = (Join-Path $jarvisHome 'files') -replace '\\', '/'
    $mem = (Join-Path $jarvisHome 'memory.txt') -replace '\\', '/'
    $usage = (Join-Path $jarvisHome 'frontier_usage.txt') -replace '\\', '/'
    @(
        'ollama_port=11434', 'ollama_model=qwen2.5:3b', 'serve_profile=assistant', 'router=on',
        'frontier_transport=claude_cli', 'frontier_model=haiku', "notes_dir=$notes",
        'jarvis_abilities=on', "memory_file=$mem", 'memory_deny=share *', "jarvis_files_dir=$files",
        "frontier_usage_file=$usage"
    ) | Set-Content -Path $conf -Encoding ascii
    Write-Host "[jarvis] created $conf"
}

$voiceArgs = @('-m', 'integrations.voice', '--cipher', $exe.FullName, '--config', $conf, '--stt-model', $SttModel)
if ($TextMode) { $voiceArgs += '--text-mode' }
if ($Wake) { $voiceArgs += '--wake' }
if ($MicDevice) { $voiceArgs += @('--mic-device', $MicDevice) }
$voice = Join-Path $jarvisHome 'voices\en_US-lessac-medium.onnx'
if (Test-Path $voice) { $voiceArgs += @('--piper-model', $voice) } else { Write-Host '[jarvis] no piper voice found; using Windows SAPI' }

Push-Location $root
try { python @voiceArgs } finally { Pop-Location }
