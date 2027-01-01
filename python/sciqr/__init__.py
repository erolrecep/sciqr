"""SciQR — Scientific QR code generation backed by ISO C17 libsciqr."""

from .cbridge import SciQRReport, encode_qr, max_byte_capacity, render_terminal, sha256_hex
from .inputs import (
    PayloadTooLargeError,
    PreparedInput,
    prepare_file_bytes,
    prepare_input,
    prepare_url_or_text,
)

__all__ = [
    "PayloadTooLargeError",
    "PreparedInput",
    "SciQRReport",
    "encode_qr",
    "max_byte_capacity",
    "prepare_file_bytes",
    "prepare_input",
    "prepare_url_or_text",
    "render_terminal",
    "sha256_hex",
]
