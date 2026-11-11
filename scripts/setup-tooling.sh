#!/usr/bin/env bash
# Setup or update dev tooling for the ESPHome MIDI component project.
# Safe to run repeatedly — each step is idempotent.
#
# What it does:
#   1. Syncs the Python venv (uv sync --dev)
#   2. Installs/upgrades ruff as a uv tool
#   3. Symlinks clangd and pylsp into ~/.local/bin
#   4. Generates compile_commands.json via PlatformIO (bootstraps with an
#      ESPHome compile first if no build dir exists yet)
#   5. Generates .clangd from the idedata JSON
#
# Requirements:
#   - uv on PATH
#   - PlatformIO installed at ~/.platformio  (auto-installed by ESPHome compile)
#   - ROCm clangd at /usr/lib64/rocm/llvm/bin/clangd
#     OR clangd on PATH already (e.g. from clang-tools-extra package)
#
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
EXAMPLE_DIR="${PROJECT_ROOT}/examples"
BUILD_DIR="${EXAMPLE_DIR}/.esphome/build/midi2"
IDEDATA="${EXAMPLE_DIR}/.esphome/idedata/midi2.json"
LOCAL_BIN="${HOME}/.local/bin"
PIO="${HOME}/.platformio/penv/bin/pio"

# Candidate clangd paths, tried in order.
CLANGD_CANDIDATES=(
    "/usr/lib64/rocm/llvm/bin/clangd"  # ROCm toolchain (Fedora)
    "/usr/bin/clangd"
    "/usr/lib/llvm-20/bin/clangd"      # Ubuntu LLVM PPA
    "/usr/lib/llvm-19/bin/clangd"
    "/usr/lib/llvm-18/bin/clangd"
)

cd "${PROJECT_ROOT}"

# ── helpers ──────────────────────────────────────────────────────────────────
step() { printf "\n\033[1;34m[%d/%d]\033[0m %s\n" "$1" "$STEPS" "$2"; }
ok()   { printf "  \033[0;32m✓\033[0m %s\n" "$1"; }
warn() { printf "  \033[0;33m⚠\033[0m  %s\n" "$1"; }
STEPS=5

# ── 1. Python venv ────────────────────────────────────────────────────────────
step 1 "Python venv (uv sync --dev)"
uv sync --dev
ok "venv synced at .venv"

# ── 2. ruff uv tool ───────────────────────────────────────────────────────────
step 2 "ruff uv tool"
# 'install' exits non-zero if already installed; 'upgrade' handles both cases.
if uv tool install ruff 2>/dev/null; then
    ok "ruff installed ($(ruff --version))"
else
    uv tool upgrade ruff 2>/dev/null || true
    ok "ruff ready ($(ruff --version 2>/dev/null || echo 'unknown'))"
fi

# ── 3. PATH symlinks ──────────────────────────────────────────────────────────
step 3 "PATH symlinks → ~/.local/bin"
mkdir -p "${LOCAL_BIN}"

# clangd: use first candidate that exists, or skip if already on PATH.
CLANGD_FOUND=false
if command -v clangd &>/dev/null && [[ "$(command -v clangd)" != "${LOCAL_BIN}/clangd" ]]; then
    ok "clangd already on PATH: $(command -v clangd)"
    CLANGD_FOUND=true
else
    for candidate in "${CLANGD_CANDIDATES[@]}"; do
        if [ -f "${candidate}" ]; then
            ln -sf "${candidate}" "${LOCAL_BIN}/clangd"
            ok "clangd → ${candidate}"
            CLANGD_FOUND=true
            break
        fi
    done
fi
if ! $CLANGD_FOUND; then
    warn "clangd not found — install clang-tools-extra or similar"
fi

# pylsp: lives in the project venv.
PYLSP_BIN="${PROJECT_ROOT}/.venv/bin/pylsp"
if [ -f "${PYLSP_BIN}" ]; then
    ln -sf "${PYLSP_BIN}" "${LOCAL_BIN}/pylsp"
    ok "pylsp → ${PYLSP_BIN}"
else
    warn "pylsp missing from venv — re-run after uv sync"
fi

# ── 4. compile_commands.json ──────────────────────────────────────────────────
step 4 "compile_commands.json (PlatformIO compiledb)"

if [ ! -f "${IDEDATA}" ]; then
    echo "  No build found — running ESPHome compile to bootstrap..."
    uv run esphome compile examples/midi2.yaml
fi

if [ -f "${PIO}" ]; then
    (cd "${BUILD_DIR}" && "${PIO}" run --target compiledb 2>&1 | grep -E 'SUCCESS|ERROR|compiledb|compile_commands' || true)
    LINE_COUNT="$(wc -l < "${BUILD_DIR}/compile_commands.json")"
    ok "compile_commands.json: ${LINE_COUNT} lines"
else
    warn "pio not found at ${PIO} — skipping compiledb (compile first)"
fi

# ── 5. .clangd ────────────────────────────────────────────────────────────────
step 5 ".clangd (generated from idedata)"
if [ -f "${IDEDATA}" ]; then
    uv run python "${SCRIPT_DIR}/gen_clangd.py" --idedata "${IDEDATA}" --out "${PROJECT_ROOT}/.clangd"
else
    warn "no idedata yet — .clangd not generated (run step 4 first)"
fi

# ── summary ───────────────────────────────────────────────────────────────────
printf "\n\033[1;32mDone.\033[0m\n"
printf "  Python LSP : %s  ruff %s\n" \
    "$(pylsp --version 2>/dev/null || echo 'pylsp ?')" \
    "$(ruff --version 2>/dev/null || echo '?')"
if command -v clangd &>/dev/null; then
    printf "  C++ LSP    : %s\n" "$(clangd --version 2>/dev/null | head -1)"
else
    printf "  C++ LSP    : clangd not on PATH\n"
fi
printf "  .clangd    : %s\n" \
    "$( [ -f "${PROJECT_ROOT}/.clangd" ] && echo "present ($(wc -l < "${PROJECT_ROOT}/.clangd") lines)" || echo "missing" )"
