---
title: SciQR
emoji: 🔬
colorFrom: teal
colorTo: blue
sdk: docker
app_port: 7860
pinned: false
short_description: ISO C17 + Flask QR generator & analyzer for scientific work
---

# SciQR — Scientific QR Code Workbench

Full **Flask + ISO C17 (`libsciqr.so`)** web interface for generating and analyzing ISO/IEC 18004 QR Code Model 2 PNGs from URLs, DOIs, text files, and scientific images.

## Features
- **Any input**: URL/DOI, text files (`.txt`, `.csv`, `.json`, `.fasta`, `.url`, `.webloc`), and images (`.png`, `.jpg`, `.webp`, `.gif`, `.bmp`, `.tiff`, `.svg`).
- **Image strategies**: Inline Data URI (adaptive Pillow WebP/JPEG compression), Hosted Full-Res Link, or Provenance Metadata JSON (with SHA-256).
- **Scientific telemetry**: Version, matrix dimensions, Reed-Solomon blocks, codewords, capacity %, dark ratio %, C17 encode latency (µs), and an 8-mask ISO/IEC 18004 penalty chart.

## Related Links
- **Zero-server WebAssembly Browser App**: https://erolrecep.github.io/sciqr/app/
- **Illustrated Technical Blog**: https://erolrecep.github.io/sciqr/
- **Source Code (GitHub)**: https://github.com/erolrecep/sciqr
