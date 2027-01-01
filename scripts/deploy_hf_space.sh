#!/usr/bin/env bash
# deploy_hf_space.sh — Stages a clean bundle and uploads it to Hugging Face Spaces
# (default: erolrecep/sciqr using the free `static` WebAssembly SDK).
#
# Prerequisites:
#   hf auth login
#
# Usage:
#   ./scripts/deploy_hf_space.sh [space_id]
#   HF_SDK=docker ./scripts/deploy_hf_space.sh [space_id]   # Requires HF PRO
set -euo pipefail

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
HF_SPACE_ID="${1:-${HF_SPACE_ID:-erolrecep/sciqr}}"
HF_SDK="${HF_SDK:-static}"

if ! command -v hf >/dev/null 2>&1; then
  echo "Error: 'hf' CLI not found. Install via: brew install huggingface-cli" >&2
  exit 1
fi

if ! hf auth whoami >/dev/null 2>&1; then
  echo "Error: Not logged in to Hugging Face." >&2
  echo "Run: hf auth login" >&2
  echo "Then re-run: make -C apps/sciqr deploy-hf" >&2
  exit 1
fi

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

if [ "$HF_SDK" = "static" ]; then
  if [ ! -f "$SRC_DIR/web_wasm/sciqr_wasm.wasm" ]; then
    echo "Error: web_wasm/sciqr_wasm.wasm missing. Run 'make -C apps/sciqr wasm' first." >&2
    exit 1
  fi
  cp "$SRC_DIR/spaces/README.md" "$TMP_DIR/README.md"
  cp "$SRC_DIR/web_wasm/index.html" "$TMP_DIR/index.html"
  cp "$SRC_DIR/web_wasm/sciqr_wasm.js" "$TMP_DIR/sciqr_wasm.js"
  cp "$SRC_DIR/web_wasm/sciqr_wasm.wasm" "$TMP_DIR/sciqr_wasm.wasm"
  COMMIT_MSG="Deploy SciQR C17 WebAssembly Static Space"
elif [ "$HF_SDK" = "docker" ]; then
  cp "$SRC_DIR/Dockerfile" "$TMP_DIR/Dockerfile"
  cp "$SRC_DIR/.dockerignore" "$TMP_DIR/.dockerignore"
  cp "$SRC_DIR/Makefile" "$TMP_DIR/Makefile"
  cp "$SRC_DIR/pyproject.toml" "$TMP_DIR/pyproject.toml"
  cp "$SRC_DIR/spaces/README.md" "$TMP_DIR/README.md"
  sed -i.bak 's/^sdk: static$/sdk: docker\napp_port: 7860/' "$TMP_DIR/README.md"
  sed -i.bak '/^app_file:/d' "$TMP_DIR/README.md"
  rm -f "$TMP_DIR/README.md.bak"
  rsync -a --exclude '__pycache__/' --exclude '*.pyc' "$SRC_DIR/c/" "$TMP_DIR/c/"
  rsync -a --exclude '__pycache__/' --exclude '*.pyc' "$SRC_DIR/python/" "$TMP_DIR/python/"
  COMMIT_MSG="Deploy SciQR C17 + Flask Docker Space"
else
  echo "Error: unsupported HF_SDK='$HF_SDK' (expected 'static' or 'docker')." >&2
  exit 1
fi

echo "Creating/verifying ${HF_SDK} Space: $HF_SPACE_ID"
hf repos create "$HF_SPACE_ID" --type space --sdk "$HF_SDK" --public --exist-ok

echo "Uploading SciQR ($HF_SDK) Space bundle -> $HF_SPACE_ID"
hf upload "$HF_SPACE_ID" "$TMP_DIR" . \
  --repo-type space \
  --commit-message "$COMMIT_MSG"

echo "Done! Space URL: https://huggingface.co/spaces/$HF_SPACE_ID"
