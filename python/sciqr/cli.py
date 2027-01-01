"""Python CLI (`sciqr-py`) wrapping the C17 libsciqr engine with Pillow image support."""

from __future__ import annotations

import argparse
import json
import platform
import subprocess
import sys
from pathlib import Path
from typing import Optional, Tuple

from .cbridge import SciQRError, encode_qr, engine_version, render_terminal
from .inputs import PayloadTooLargeError, prepare_input, prepare_url_or_text


def _parse_hex_rgb(value: str) -> Tuple[int, int, int]:
    s = value.strip().lstrip("#")
    if len(s) != 6:
        raise argparse.ArgumentTypeError(f"Invalid hex color '{value}' (expected RRGGBB)")
    try:
        return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16))
    except ValueError as exc:
        raise argparse.ArgumentTypeError(f"Invalid hex color '{value}'") from exc


def _open_image(path: Path) -> None:
    opener = "open" if platform.system() == "Darwin" else "xdg-open"
    try:
        subprocess.run([opener, str(path)], check=False)
    except OSError:
        pass


def _default_output_path(input_val: str, is_file: bool) -> Path:
    if not is_file or input_val == "-":
        return Path("qr_output.png")
    p = Path(input_val)
    return Path(f"{p.stem}_qr.png")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="sciqr-py",
        description="Scientific QR code generator CLI (Python + ISO C17 libsciqr + Pillow)",
    )
    parser.add_argument("input", help="URL, text string, text/image file path, or '-' for stdin")
    parser.add_argument("-o", "--output", type=Path, help="Output PNG path")
    parser.add_argument("-e", "--ec", choices=["L", "M", "Q", "H", "l", "m", "q", "h"], default="M",
                        help="Error correction level (default: M)")
    parser.add_argument("-s", "--scale", type=int, default=10, help="Pixels per module (default: 10)")
    parser.add_argument("-b", "--border", type=int, default=4, help="Quiet zone in modules (default: 4)")
    parser.add_argument("-m", "--mask", type=int, choices=range(8), default=None,
                        help="Force mask pattern 0..7 (default: auto-optimal)")
    parser.add_argument("--image-mode", choices=["inline", "metadata", "raw"], default="inline",
                        help="How to encode image files (default: inline with adaptive Pillow compression)")
    parser.add_argument("--text-mode", choices=["auto", "metadata", "truncate"], default="auto",
                        help="How to encode text files (default: auto exact)")
    parser.add_argument("--fg", type=_parse_hex_rgb, default=(0, 0, 0), help="Foreground hex color")
    parser.add_argument("--bg", type=_parse_hex_rgb, default=(255, 255, 255), help="Background hex color")
    parser.add_argument("--no-open", action="store_true", help="Do not open generated PNG image viewer")
    parser.add_argument("--no-ascii", action="store_true", help="Suppress terminal Unicode QR preview")
    parser.add_argument("--json", action="store_true", help="Print machine-readable JSON diagnostics")
    return parser


def main(argv: Optional[list[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    ec = args.ec.upper()

    try:
        if args.input == "-":
            raw_text = sys.stdin.read()
            prepared = prepare_url_or_text(raw_text, ec=ec)
            is_file = False
        else:
            prepared, is_file = prepare_input(
                args.input,
                ec=ec,
                image_mode=args.image_mode,
                text_mode=args.text_mode,
            )

        png_bytes, report, matrix = encode_qr(
            prepared.payload_bytes,
            ec=ec,
            mask=-1 if args.mask is None else args.mask,
            scale=args.scale,
            border=args.border,
            fg=args.fg,
            bg=args.bg,
        )
    except (PayloadTooLargeError, SciQRError, ValueError, FileNotFoundError) as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 1

    out_path = args.output if args.output is not None else _default_output_path(args.input, is_file)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(png_bytes)

    if args.json:
        doc = {
            "output": str(out_path),
            "input_kind": prepared.input_kind,
            "strategy": prepared.strategy,
            "original_bytes": prepared.original_size,
            "encoded_bytes": prepared.encoded_size,
            "sha256": prepared.sha256,
            "note": prepared.note,
            **report.to_dict(),
        }
        print(json.dumps(doc, indent=2))
    else:
        if not args.no_ascii:
            print()
            print(render_terminal(matrix, border=min(args.border, 2)))
            print()
        print(f"SciQR v{engine_version()} (Python -> C17 libsciqr)")
        print(f"  Input Kind  : {prepared.input_kind} ({prepared.strategy})")
        print(f"  Payload     : {prepared.encoded_size:,} B encoded (original: {prepared.original_size:,} B)")
        print(f"  SHA-256     : {prepared.sha256}")
        print(
            f"  QR Spec     : Version {report.version} ({report.size}x{report.size}), "
            f"EC-{report.ec_level}, Mode={report.mode}, Mask={report.mask} "
            f"(penalty={report.mask_penalties[report.mask]})"
        )
        print(
            f"  Codewords   : {report.data_codewords} data + {report.ec_codewords} EC "
            f"= {report.total_codewords} total ({report.num_blocks} RS blocks)"
        )
        print(
            f"  Density     : {report.dark_ratio * 100:.1f}% dark "
            f"({report.dark_modules}/{report.total_modules} modules), "
            f"Encode={report.encode_time_us:.1f} us"
        )
        print(f"  Output PNG  : {out_path}")
        if prepared.note:
            print(f"  Note        : {prepared.note}")

    if not args.no_open:
        _open_image(out_path)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
