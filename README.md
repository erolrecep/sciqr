# SciQR — Scientific QR Code Engine, CLI & Web Workbench

A zero-dependency **ISO C17** QR Code Model 2 (Versions 1–40, EC levels L/M/Q/H) and PNG encoder shared library (`libsciqr`), compiled cleanly for **native CLI**, **Python/Flask**, **WebAssembly**, and **Docker**.

## Live Demos & Interactive Tools

| Demo | Link | Notes |
| :--- | :--- | :--- |
| **Live Browser App (C17 WebAssembly)** | https://erolrecep.github.io/sciqr/app/ | Always-on, zero cold starts, 100% client-side (`libsciqr.wasm`). Files never leave your device. |
| **Illustrated Technical Blog** | https://erolrecep.github.io/sciqr/ | Story of the QR code (1994–present), interactive Version 2 anatomy SVG, 7-stage pipeline, and live telemetry. |
| **Hugging Face Spaces (Static WASM)** | https://huggingface.co/spaces/erolrecep/sciqr | Free Static Space running `libsciqr.wasm` directly in-browser (direct URL: https://erolrecep-sciqr.static.hf.space). |
| **Flask + Docker Self-Host / Render / HF PRO** | `Dockerfile` | Full server-side Flask + `libsciqr.so` + Pillow workbench including hosted full-res links (`make docker-run` or `HF_SDK=docker make deploy-hf`). |

## Components

1. **Native C terminal CLI (`build/sciqr`)** — instant, zero-dependency encoding for URLs, text files, and images with Unicode terminal preview, PNG export, and SHA-256 provenance reporting.
2. **Python CLI (`sciqr-py`)** — calls `libsciqr` via `ctypes` and adds adaptive Pillow image compression so even large scientific figures can be embedded directly as scannable `data:image/...;base64,...` QR codes.
3. **Flask Web Interface (`sciqr-web`)** — offline-capable scientific workbench supporting URL/text input, text file uploads, and image uploads with Inline Data URI, Hosted Full-Res Link, and Provenance Metadata modes, plus an 8-mask penalty score chart and full ISO/IEC 18004 telemetry.
4. **WebAssembly Browser App (`web_wasm/`)** — compiles the exact C17 core to `sciqr_wasm.wasm` with client-side Canvas WebP/JPEG image compression and FIPS 180-4 SHA-256 hashing.

## Quickstart

### 1. Build the C17 library & native CLI
```bash
cd apps/sciqr
make all
make test
```

### 2. Use the native C terminal tool
```bash
# URL -> terminal preview + opens PNG
./build/sciqr "https://doi.org/10.1038/s41586-020-2649-2"

# Text file -> encodes verbatim (or use --mode metadata / --mode truncate)
./build/sciqr sample_notes.txt

# Image file -> inline Data URI if within capacity, else metadata JSON
./build/sciqr figure.png -e M -o figure_qr.png

# Headless / JSON diagnostics
./build/sciqr --no-open --no-ascii --json "https://example.org/lab"
```

### 3. Set up Python environment & Flask web app
```bash
make venv

# Python CLI (with adaptive Pillow compression for images)
.venv/bin/sciqr-py figure.png -e L -o figure_qr.png
.venv/bin/sciqr-py sample_notes.txt
.venv/bin/sciqr-py "https://example.org/dataset"

# Flask web interface (http://127.0.0.1:5050)
make web
```

### 4. Build WebAssembly or Deploy to Hugging Face Spaces
```bash
# Compile C17 core -> web_wasm/sciqr_wasm.{js,wasm} via Docker emsdk
make wasm
node tests/test_wasm.mjs

# Build & run the Hugging Face Spaces Docker image locally (port 7860)
make docker-build
make docker-run

# Upload free Static WASM Space to Hugging Face (https://huggingface.co/spaces/erolrecep/sciqr)
hf auth login
make deploy-hf

# Optional: upload Docker Flask Space (requires Hugging Face PRO)
HF_SDK=docker make deploy-hf
```

## Verification
```bash
# C unit tests + pytest (if .venv exists)
make test

# AddressSanitizer + UndefinedBehaviorSanitizer
make test-sanitizers

# Independent Apple CoreImage decoder verification across all 40 versions × 4 EC levels (160 PNGs)
make verify-macos

# WebAssembly Node.js verification
node tests/test_wasm.mjs
```

## Architecture
```
apps/sciqr/
├── Dockerfile                # Hugging Face Spaces container (non-root, port 7860, gunicorn)
├── spaces/README.md          # Hugging Face Spaces YAML frontmatter & docs
├── c/
│   ├── include/sciqr.h       # Public C17 ABI (matrix, telemetry report, PNG, SHA-256)
│   └── src/
│       ├── qr_tables.c       # ISO/IEC 18004 Table 9 & alignment positions (incl. V32)
│       ├── qr_encode.c       # Mode detection, RS GF(2^8), interleaving, masks, BCH
│       ├── png_writer.c      # Zero-dependency 1-bit grayscale & 24-bit RGB PNG writer
│       ├── sha256.c          # FIPS 180-4 SHA-256 provenance hashing
│       ├── sciqr_cli.c       # Native C CLI
│       └── sciqr_wasm.c      # Emscripten WebAssembly export wrapper
├── python/sciqr/
│   ├── cbridge.py            # Strict ctypes wrapper for libsciqr
│   ├── inputs.py             # URL, text, and adaptive Pillow image pipeline
│   ├── cli.py                # Python CLI (`sciqr-py`)
│   └── web/                  # Flask app, templates, and offline CSS
├── web_wasm/                 # Zero-server browser edition (index.html + sciqr_wasm.{js,wasm})
├── blog/story-of-qr-code.md  # Markdown companion to https://erolrecep.github.io/sciqr/
├── scripts/
│   ├── sync_to_github.sh     # Mirror & push to GitHub
│   └── deploy_hf_space.sh    # Stage & upload Docker Space to Hugging Face
└── tests/
    ├── test_c_qr.c
    ├── verify_qr_macos.swift
    ├── test_python_and_flask.py
    └── test_wasm.mjs
```
