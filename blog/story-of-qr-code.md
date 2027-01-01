# The Story of the QR Code—and Building One from Scratch in C17 & Python

*Author: Recep Erol · Published: December 31, 2026*  
*Live illustrated web edition: https://erolrecep.github.io/sciqr/*

Almost every smartphone camera can lock onto a small black-and-white square in milliseconds—upside down, skewed, or partially smudged—and recover exact bytes. Behind that convenience sits a 1994 factory-floor problem and an elegant stack of finite-field mathematics.

## 1. The Story of the QR Code (1994–Present)

In the early 1990s, Toyota's *Kanban* inventory system hit a hard ceiling with 1D barcodes, which hold only about 20 alphanumeric characters. Assembly-line workers often had to scan **ten or more barcodes** on a single container of parts.

In 1992, **Denso Wave** assigned engineer **Masahiro Hara** and a two-person team to build a 2D successor capable of holding far more data and scanning rapidly from any direction. Inspired by lunchtime games of **Go**, Hara searched thousands of printed materials to find a black-to-white run-length ratio that almost never appears naturally—discovering **`1 : 1 : 3 : 1 : 1`**.

Three finder targets using that ratio placed at three corners give a scanner position, scale, rotation, and perspective transform in a single pass. Released in 1994 as the *Quick Response* (QR) Code, it became international standard **ISO/IEC 18004** in 2000. Crucially, Denso Wave chose **not to exercise its patent rights**, turning a manufacturing tool into open global infrastructure.

## 2. Anatomy of a QR Matrix

A QR Code Model 2 symbol has dimension `size = 17 + 4 * V`, scaling from Version 1 (`21 × 21`) to Version 40 (`177 × 177`). Fixed function patterns claim their coordinates first:

- **Finder patterns (3× 7×7) + 1-module separators** (`1:1:3:1:1` cross-section in any direction).
- **Timing patterns** on row 6 and column 6 (alternating dark/light).
- **Alignment patterns (5×5, V2+)** for perspective anchoring (including ISO's special `step = 26` rule at Version 32).
- **Format info (2× 15 bits) + dark module** at `(8, size - 8)` protecting EC level and mask ID with `BCH(15,5) ⊕ 0x5412`.
- **Zig-zag data & ECC sweep** moving upward/downward in 2-column strips from bottom-right to left, skipping vertical timing column 6.

## 3. Inside the 7-Stage Encoding Pipeline

1. **Input adaptation** (URL, UTF-8 text, or image Data URI / SHA-256 provenance metadata).
2. **Mode selection & bit packing** (Numeric, Alphanumeric, or Byte; pick smallest version; pad with `0xEC`, `0x11`).
3. **Reed-Solomon ECC over GF(2⁸)** modulo primitive polynomial `x⁸ + x⁴ + x³ + x² + 1` (`0x11D`).
4. **Block interleaving** across short (Group 1) and long (Group 2) blocks for burst-error resilience.
5. **Matrix placement** of function patterns followed by zig-zag codewords.
6. **8-mask penalty scoring** (ISO/IEC 18004 Rules 1–4) choosing the lowest-penalty mask and encoding `BCH(15,5)`.
7. **Zero-dependency PNG output** (1-bit grayscale B/W or 24-bit RGB) + Unicode half-block terminal preview.

| Version | Matrix Size | EC-L (~7%) | EC-M (~15%) | EC-Q (~25%) | EC-H (~30%) |
|---------|-------------|------------|-------------|-------------|-------------|
| V1 | 21 × 21 | 17 B | 14 B | 11 B | 7 B |
| V3 | 29 × 29 | 53 B | 42 B | 32 B | 24 B |
| V10 | 57 × 57 | 271 B | 213 B | 151 B | 119 B |
| V40 | 177 × 177 | 2,953 B | 2,331 B | 1,663 B | 1,273 B |

## 4. SciQR: One C17 Core, Three Interfaces

SciQR puts the entire ISO/IEC 18004 encoder, PNG writer, and SHA-256 hasher inside `libsciqr.{dylib,so}` (`-std=c17 -Wall -Wextra -Werror`) and exposes it through:

- **`build/sciqr`** — Zero-dependency native C CLI.
- **`sciqr-py`** — Python CLI (`ctypes` bridge + adaptive Pillow WebP/JPEG image compression into scannable Data URIs).
- **Flask Web Workbench** — Interactive browser UI supporting Inline Data URI, Hosted Full-Res Link, and Provenance Metadata JSON modes plus an 8-mask penalty bar chart.

## 5. Live Verification Example

Encoding `https://erolrecep.github.io/sciqr/` with `./build/sciqr --no-open --json -e M -s 10 -b 4`:

- **Version 3** (`29 × 29`), **EC-M**, **Byte mode**, **Mask 2** (penalty `767`)
- **All 8 mask penalties**: `[888, 839, 767, 800, 894, 904, 1022, 890]`
- **Codewords**: `44` data + `26` EC = `70` total (`1` RS block), `34 / 42 B` (81.0% used)
- **Dark ratio**: `51.5%`, **Encode latency**: `92.0 µs`
- **SHA-256**: `37df95cf49d8146beffa0f7c2af9ef239b2e2981c4e20ed20ccf994dbdb98066`
