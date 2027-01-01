#!/usr/bin/env bash
# sync_to_github.sh — Mirrors this monorepo project to the standalone private
# GitHub clone, commits any changes, and pushes to origin/main.
#
# Usage:
#   ./scripts/sync_to_github.sh ["Optional commit message"]
#   SYNC_TARGET=/path/to/clone ./scripts/sync_to_github.sh ["Message"]
set -euo pipefail

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
REPO_URL="${SYNC_REPO_URL:-https://github.com/erolrecep/sciqr.git}"
SYNC_TARGET="${SYNC_TARGET:-/Users/erolrecep/Developer/sciqr}"
COMMIT_MSG="${1:-Sync sciqr from monorepo ($(date '+%Y-%m-%d %H:%M'))}"

if [ ! -d "$SYNC_TARGET/.git" ]; then
  echo "Cloning $REPO_URL -> $SYNC_TARGET"
  mkdir -p "$(dirname "$SYNC_TARGET")"
  git clone "$REPO_URL" "$SYNC_TARGET"
fi

echo "Syncing $SRC_DIR/ -> $SYNC_TARGET/"
rsync -a --delete \
  --exclude '.git/' \
  --exclude 'build/' \
  --exclude '.venv/' \
  --exclude 'web_uploads/' \
  --exclude '__pycache__/' \
  --exclude '*.pyc' \
  --exclude '.pytest_cache/' \
  --exclude '*.egg-info/' \
  --exclude '.DS_Store' \
  --exclude '*_qr.png' \
  --exclude 'qr_output.png' \
  "$SRC_DIR/" "$SYNC_TARGET/"

if [ -z "$(git -C "$SYNC_TARGET" status --porcelain)" ]; then
  echo "Already up to date — no changes to commit or push."
  exit 0
fi

echo "Committing and pushing changes..."
git -C "$SYNC_TARGET" add -A
git -C "$SYNC_TARGET" commit -m "$COMMIT_MSG"
git -C "$SYNC_TARGET" push origin main
echo "Done: synced to $REPO_URL"
