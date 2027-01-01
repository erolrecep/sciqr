---
title: SciQR
emoji: 🔬
colorFrom: green
colorTo: blue
sdk: static
app_file: index.html
pinned: false
short_description: ISO C17 WebAssembly QR generator & analyzer for science
---

# SciQR — Scientific QR Code Workbench

Zero-server **ISO C17 → WebAssembly (`libsciqr.wasm`)** web interface for generating and analyzing ISO/IEC 18004 QR Code Model 2 PNGs from URLs, DOIs, text files, and scientific images—100% client-side, so files never leave your browser.

## Features
- **Any input**: URL/DOI, text files (`.txt`, `.csv`, `.json`, `.fasta`, `.url`, `.webloc`), and images (`.png`, `.jpg`, `.webp`, `.gif`, `.bmp`, `.svg`).
- **Image strategies**: Inline Data URI (adaptive browser Canvas WebP/JPEG compression) or Provenance Metadata JSON (with FIPS 180-4 SHA-256 computed in C17 WASM).
- **Scientific telemetry**: Version, matrix dimensions, Reed-Solomon blocks, codewords, capacity %, dark ratio %, WASM encode latency (µs), and an 8-mask ISO/IEC 18004 penalty chart.

## Related Links
- **GitHub Pages Live Mirror**: https://erolrecep.github.io/sciqr/app/
- **Illustrated Technical Blog**: https://erolrecep.github.io/sciqr/
- **Source Code & Self-Hosted Flask/Docker**: https://github.com/erolrecep/sciqr *(includes `Dockerfile` for local Docker, Render, or HF PRO)*
