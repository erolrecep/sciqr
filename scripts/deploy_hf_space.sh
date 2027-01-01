#!/usr/bin/env bash
# deploy_hf_space.sh — Stages a clean Docker Space bundle and uploads it to
# Hugging Face Spaces (default: erolrecep/sciqr).
#
# Prerequisites:
#   hf auth login
#
# Usage:
#   ./scripts/deploy_hf_space.sh [space_id]
set -euo pipefail

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
HF_SPACE_ID="${1:-${HF_SPACE_ID:-erolrecep/sciqr}}"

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

cp "$SRC_DIR/Dockerfile" "$TMP_DIR/Dockerfile"
cp "$SRC_DIR/.dockerignore" "$TMP_DIR/.dockerignore"
cp "$SRC_DIR/Makefile" "$TMP_DIR/Makefile"
cp "$SRC_DIR/pyproject.toml" "$TMP_DIR/pyproject.toml"
cp "$SRC_DIR/spaces/README.md" "$TMP_DIR/README.md"
rsync -a --exclude '__pycache__/' --exclude '*.pyc' "$SRC_DIR/c/" "$TMP_DIR/c/"
rsync -a --exclude '__pycache__/' --exclude '*.pyc' "$SRC_DIR/python/" "$TMP_DIR/python/"

echo "Creating/verifying Docker Space: $HF_SPACE_ID"
hf repo create "$HF_SPACE_ID" --repo-type space --space-sdk docker --exist-ok

echo "Uploading SciQR Docker Space bundle -> $HF_SPACE_ID"
hf upload "$HF_SPACE_ID" "$TMP_DIR" . \
  --repo-type space \
  --commit-message "Deploy SciQR C17 + Flask Docker Space"

echo "Done! Space URL: https://huggingface.co/spaces/$HF_SPACE_ID"
