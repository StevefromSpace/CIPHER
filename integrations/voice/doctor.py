"""Read-only voice setup doctor for CIPHER (Windows-first, stdlib only).

Reports what is present and prints exact install commands for what is missing.
Never installs anything. The only network access is GET to Ollama on loopback.
"""

import importlib.util
import json
import os
import subprocess
import sys
import urllib.request

OLLAMA_DEFAULT_PORT = 11434
CONFIG_FILE_NAME = "cipher.conf"
OLLAMA_TIMEOUT_SECONDS = 3
SAPI_TIMEOUT_SECONDS = 20
SAPI_VOICE_COUNT_COMMAND = (
    "Add-Type -AssemblyName System.Speech; "
    "(New-Object System.Speech.Synthesis.SpeechSynthesizer)"
    ".GetInstalledVoices().Count"
)
MIN_PYTHON = (3, 9)

# (label, importable module names, pip install command). Any module name counts.
OPTIONAL_PACKAGES = (
    ("sounddevice", ("sounddevice",), "python -m pip install sounddevice"),
    ("faster-whisper", ("faster_whisper",), "python -m pip install faster-whisper"),
    (
        "VAD (silero-vad or webrtcvad)",
        ("silero_vad", "webrtcvad"),
        "python -m pip install webrtcvad",
    ),
    ("kokoro-onnx", ("kokoro_onnx",), "python -m pip install kokoro-onnx"),
    ("piper-tts", ("piper",), "python -m pip install piper-tts"),
)


def check_python_version(version_info=sys.version_info):
    """Return (passed, line) for the running interpreter version."""
    current = tuple(version_info[:2])
    wanted = ".".join(str(part) for part in MIN_PYTHON)
    found = ".".join(str(part) for part in current)
    if current >= MIN_PYTHON:
        return True, f"PASS  python {found} (>= {wanted})"
    return False, f"MISSING  python {found}; need >= {wanted}. Install Python 3.11 from python.org"


def find_cipher_exe(repo_root):
    """Return the path of the CIPHER build output, or None.

    shutil.which("cipher") is deliberately not used: on Windows it matches the
    unrelated system32\\cipher.exe (EFS encryption tool).
    """
    candidates = (
        os.path.join(repo_root, "build", "Release", "cipher.exe"),
        os.path.join(repo_root, "build", "cipher.exe"),
        os.path.join(repo_root, "build", "bin", "cipher.exe"),
    )
    for path in candidates:
        if os.path.isfile(path):
            return path
    return None


def check_cipher_exe(repo_root):
    """Return (passed, line) for the CIPHER binary."""
    path = find_cipher_exe(repo_root)
    if path:
        return True, f"PASS  cipher executable: {path}"
    return False, (
        "MISSING  cipher executable. Build it: "
        "powershell -ExecutionPolicy Bypass -File scripts\\verify.ps1"
    )


def parse_ollama_tags(payload_text):
    """Return sorted model names from an /api/tags JSON payload.

    Raises ValueError on malformed JSON or an unexpected shape.
    """
    try:
        payload = json.loads(payload_text)
    except json.JSONDecodeError as error:
        raise ValueError(f"invalid JSON from Ollama: {error}") from error
    models = payload.get("models") if isinstance(payload, dict) else None
    if not isinstance(models, list):
        raise ValueError("Ollama /api/tags has no 'models' list")
    names = [m.get("name") for m in models if isinstance(m, dict) and m.get("name")]
    return sorted(names)


def fetch_ollama_tags(opener=urllib.request.urlopen, port=OLLAMA_DEFAULT_PORT):
    """GET the loopback Ollama tag list. Returns (model_names, error_text)."""
    url = f"http://127.0.0.1:{port}/api/tags"
    try:
        with opener(url, timeout=OLLAMA_TIMEOUT_SECONDS) as response:
            body = response.read(1024 * 1024).decode("utf-8", errors="replace")
        return parse_ollama_tags(body), None
    except (OSError, ValueError) as error:
        return None, str(error)


def check_ollama(opener=urllib.request.urlopen, port=OLLAMA_DEFAULT_PORT):
    """Return (passed, lines) for Ollama reachability and installed models."""
    models, error = fetch_ollama_tags(opener, port)
    if error is not None:
        return False, [
            f"MISSING  Ollama not reachable at 127.0.0.1:{port} ({error}). "
            "Start it with: ollama serve"
        ]
    if not models:
        return False, [
            "MISSING  Ollama reachable but no models. Pull one: ollama pull qwen2.5:3b"
        ]
    lines = [f"PASS  Ollama reachable, {len(models)} model(s): {', '.join(models)}"]
    return True, lines


def read_cipher_conf(path):
    """Return {key: value} from a cipher.conf file. Missing file gives {}; '#' lines are comments."""
    try:
        with open(path, encoding="utf-8") as handle:
            lines = handle.read().splitlines()
    except OSError:
        return {}
    values = {}
    for line in lines:
        text = line.strip()
        if not text or text.startswith("#") or "=" not in text:
            continue
        key, value = text.split("=", 1)
        values[key.strip()] = value.strip()
    return values


def check_llama_model(model_path):
    """Return (passed, line) for a llama.cpp .gguf model file."""
    if not os.path.isfile(model_path):
        return False, f"MISSING  llama_model_path not found: {model_path}. Point it at a .gguf file in cipher.conf"
    if not model_path.lower().endswith(".gguf"):
        return False, f"MISSING  llama_model_path is not a .gguf file: {model_path}. Use a .gguf model"
    return True, f"PASS  llama.cpp model: {model_path}"


def check_local_model(config, opener=urllib.request.urlopen):
    """Return (passed, lines) for the local model named in cipher.conf.

    ollama_port wins (checked as today, on that port); otherwise llama_model_path; otherwise info only.
    """
    port = config.get("ollama_port")
    if port:
        return check_ollama(opener, port=port)
    model_path = config.get("llama_model_path")
    if model_path:
        passed, line = check_llama_model(model_path)
        return passed, [line]
    return True, ["INFO  no local model configured (frontier-only mode)"]


def check_optional_packages(find_spec=importlib.util.find_spec):
    """Return a list of (passed, line) for optional voice packages."""
    results = []
    for label, modules, install in OPTIONAL_PACKAGES:
        if any(find_spec(name) is not None for name in modules):
            results.append((True, f"PASS  {label} importable"))
        else:
            results.append((False, f"MISSING  {label}. Install: {install}"))
    return results


def check_sapi(run=subprocess.run):
    """Return (passed, line) for Windows SAPI TTS via System.Speech."""
    if sys.platform != "win32":
        return False, "MISSING  Windows SAPI TTS (not on Windows)"
    command = ["powershell", "-NoProfile", "-NonInteractive", "-Command", SAPI_VOICE_COUNT_COMMAND]
    try:
        result = run(command, capture_output=True, text=True, timeout=SAPI_TIMEOUT_SECONDS)
    except (OSError, subprocess.SubprocessError) as error:
        return False, f"MISSING  Windows SAPI TTS check failed ({error})"
    count = result.stdout.strip() if result.returncode == 0 else ""
    if count.isdigit() and int(count) > 0:
        return True, f"PASS  Windows SAPI TTS works ({count} voice(s))"
    return False, "MISSING  Windows SAPI TTS: no voices via System.Speech"


def check_microphone(find_spec=importlib.util.find_spec):
    """Return (passed, line) for an input device, using sounddevice if present."""
    if find_spec("sounddevice") is None:
        return False, "MISSING  microphone (cannot query without sounddevice)"
    try:
        import sounddevice
        devices = sounddevice.query_devices()
    except Exception as error:  # sounddevice raises OSError/PortAudio errors on import
        return False, f"MISSING  microphone query failed ({error})"
    inputs = [d for d in devices if d.get("max_input_channels", 0) > 0]
    if inputs:
        return True, f"PASS  microphone: {inputs[0].get('name', 'unnamed')}"
    return False, "MISSING  microphone: no input device found"


def check_adapter_errors(adapters):
    """Return (passed, line) per named adapter that exposes last_error(); others are skipped."""
    results = []
    for name, adapter in adapters.items():
        probe = getattr(adapter, "last_error", None)
        if probe is None:
            continue
        error = probe()
        if error:
            results.append((False, f"MISSING  {name} last error: {error}"))
        else:
            results.append((True, f"PASS  {name} no errors"))
    return results


def run_doctor(repo_root, write=print, adapters=None):
    """Print all checks. Returns the number of MISSING items.

    `adapters` ({"STT": stt, "TTS": tts}) optionally adds each live adapter's last_error()."""
    missing = 0
    checks = [
        check_python_version(),
        check_cipher_exe(repo_root),
    ]
    config = read_cipher_conf(os.path.join(repo_root, CONFIG_FILE_NAME))
    local_ok, local_lines = check_local_model(config)
    checks.extend((local_ok, line) for line in local_lines)
    checks.extend(check_optional_packages())
    checks.append(check_sapi())
    checks.append(check_microphone())
    checks.extend(check_adapter_errors(adapters or {}))
    for passed, line in checks:
        write(line)
        missing += 0 if passed else 1
    write(f"Summary: {len(checks) - missing} PASS, {missing} MISSING. Nothing was installed.")
    return missing


def main():
    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
    run_doctor(repo_root)
    return 0


if __name__ == "__main__":
    sys.exit(main())
