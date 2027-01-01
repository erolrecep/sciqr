"""Strict ctypes bindings for the zero-dependency ISO C17 libsciqr library."""

from __future__ import annotations

import ctypes
import platform
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Dict, List, Optional, Tuple

SCIQR_MAX_VERSION = 40
SCIQR_MAX_SIZE = 177
SCIQR_MAX_MODULES = SCIQR_MAX_SIZE * SCIQR_MAX_SIZE

EC_NAME_TO_INT: Dict[str, int] = {"L": 0, "M": 1, "Q": 2, "H": 3}
EC_INT_TO_NAME: Dict[int, str] = {v: k for k, v in EC_NAME_TO_INT.items()}

MODE_NAME_TO_INT: Dict[str, int] = {
    "auto": 0,
    "numeric": 1,
    "alphanumeric": 2,
    "byte": 3,
}
MODE_INT_TO_NAME: Dict[int, str] = {
    0: "Auto",
    1: "Numeric",
    2: "Alphanumeric",
    3: "Byte",
}


class _SciQROptionsC(ctypes.Structure):
    _fields_ = [
        ("ec_level", ctypes.c_int),
        ("min_version", ctypes.c_int),
        ("max_version", ctypes.c_int),
        ("mask", ctypes.c_int),
        ("mode", ctypes.c_int),
    ]


class _SciQRReportC(ctypes.Structure):
    _fields_ = [
        ("version", ctypes.c_int),
        ("size", ctypes.c_int),
        ("ec_level", ctypes.c_int),
        ("mode", ctypes.c_int),
        ("mask", ctypes.c_int),
        ("mask_penalties", ctypes.c_int * 8),
        ("data_bytes", ctypes.c_int),
        ("data_codewords", ctypes.c_int),
        ("ec_codewords", ctypes.c_int),
        ("total_codewords", ctypes.c_int),
        ("num_blocks", ctypes.c_int),
        ("capacity_bytes", ctypes.c_int),
        ("dark_modules", ctypes.c_int),
        ("total_modules", ctypes.c_int),
        ("dark_ratio", ctypes.c_double),
        ("encode_time_us", ctypes.c_double),
    ]


class _SciQRMatrixC(ctypes.Structure):
    _fields_ = [
        ("version", ctypes.c_int),
        ("size", ctypes.c_int),
        ("modules", ctypes.c_uint8 * SCIQR_MAX_MODULES),
    ]


class _SciQRPngOptionsC(ctypes.Structure):
    _fields_ = [
        ("scale", ctypes.c_int),
        ("border", ctypes.c_int),
        ("fg_r", ctypes.c_uint8),
        ("fg_g", ctypes.c_uint8),
        ("fg_b", ctypes.c_uint8),
        ("bg_r", ctypes.c_uint8),
        ("bg_g", ctypes.c_uint8),
        ("bg_b", ctypes.c_uint8),
    ]


@dataclass(frozen=True)
class SciQRReport:
    version: int
    size: int
    ec_level: str
    mode: str
    mask: int
    mask_penalties: List[int]
    data_bytes: int
    data_codewords: int
    ec_codewords: int
    total_codewords: int
    num_blocks: int
    capacity_bytes: int
    dark_modules: int
    total_modules: int
    dark_ratio: float
    encode_time_us: float

    @property
    def capacity_utilization(self) -> float:
        if self.capacity_bytes <= 0:
            return 0.0
        return self.data_bytes / self.capacity_bytes

    def to_dict(self) -> Dict[str, object]:
        d = asdict(self)
        d["capacity_utilization"] = round(self.capacity_utilization, 4)
        return d


class SciQRError(RuntimeError):
    """Error returned by libsciqr."""


_ROOT = Path(__file__).resolve().parents[2]
_LIB: Optional[ctypes.CDLL] = None


def _get_lib() -> ctypes.CDLL:
    global _LIB
    if _LIB is not None:
        return _LIB

    ext = "dylib" if platform.system() == "Darwin" else "so"
    candidates = [
        _ROOT / "build" / f"libsciqr.{ext}",
        Path.cwd() / "build" / f"libsciqr.{ext}",
    ]
    lib_path = next((p for p in candidates if p.exists()), None)
    if lib_path is None:
        raise FileNotFoundError(
            f"Could not locate libsciqr.{ext} under {_ROOT / 'build'}. "
            "Run `make -C apps/sciqr all` first."
        )

    lib = ctypes.CDLL(str(lib_path))

    lib.sciqr_encode.argtypes = [
        ctypes.c_char_p,
        ctypes.c_size_t,
        ctypes.POINTER(_SciQROptionsC),
        ctypes.POINTER(_SciQRMatrixC),
        ctypes.POINTER(_SciQRReportC),
    ]
    lib.sciqr_encode.restype = ctypes.c_int

    lib.sciqr_max_byte_capacity.argtypes = [ctypes.c_int, ctypes.c_int]
    lib.sciqr_max_byte_capacity.restype = ctypes.c_int

    lib.sciqr_encode_png_buffer.argtypes = [
        ctypes.POINTER(_SciQRMatrixC),
        ctypes.POINTER(_SciQRPngOptionsC),
        ctypes.POINTER(ctypes.POINTER(ctypes.c_uint8)),
        ctypes.POINTER(ctypes.c_size_t),
    ]
    lib.sciqr_encode_png_buffer.restype = ctypes.c_int

    lib.sciqr_free.argtypes = [ctypes.c_void_p]
    lib.sciqr_free.restype = None

    lib.sciqr_sha256_hex.argtypes = [
        ctypes.c_char_p,
        ctypes.c_size_t,
        ctypes.c_char_p,
    ]
    lib.sciqr_sha256_hex.restype = None

    lib.sciqr_status_str.argtypes = [ctypes.c_int]
    lib.sciqr_status_str.restype = ctypes.c_char_p

    lib.sciqr_version_str.argtypes = []
    lib.sciqr_version_str.restype = ctypes.c_char_p

    _LIB = lib
    return lib


def engine_version() -> str:
    lib = _get_lib()
    raw = lib.sciqr_version_str()
    return raw.decode("ascii") if raw else "unknown"


def _ec_to_int(ec: str | int) -> int:
    if isinstance(ec, int):
        if ec not in EC_INT_TO_NAME:
            raise ValueError(f"Invalid EC level: {ec}")
        return ec
    key = ec.strip().upper()
    if key not in EC_NAME_TO_INT:
        raise ValueError(f"Invalid EC level '{ec}' (expected L, M, Q, or H)")
    return EC_NAME_TO_INT[key]


def max_byte_capacity(ec: str | int = "M", version: int = SCIQR_MAX_VERSION) -> int:
    lib = _get_lib()
    ec_i = _ec_to_int(ec)
    cap = lib.sciqr_max_byte_capacity(int(version), ec_i)
    if cap < 0:
        raise ValueError(f"Invalid version ({version}) or EC level ({ec})")
    return int(cap)


def sha256_hex(data: bytes) -> str:
    lib = _get_lib()
    out = ctypes.create_string_buffer(65)
    c_buf = ctypes.create_string_buffer(data, len(data)) if data else ctypes.c_char_p(b"")
    lib.sciqr_sha256_hex(c_buf, len(data), out)
    return out.value.decode("ascii")


def encode_qr(
    data: bytes,
    ec: str | int = "M",
    mask: int = -1,
    mode: str = "auto",
    scale: int = 10,
    border: int = 4,
    fg: Tuple[int, int, int] = (0, 0, 0),
    bg: Tuple[int, int, int] = (255, 255, 255),
    min_version: int = 1,
    max_version: int = SCIQR_MAX_VERSION,
) -> Tuple[bytes, SciQRReport, List[List[int]]]:
    """Encode raw payload bytes into PNG bytes, diagnostics report, and 2D module matrix."""
    if not isinstance(data, (bytes, bytearray, memoryview)):
        raise TypeError("data must be bytes-like")
    payload = bytes(data)

    ec_i = _ec_to_int(ec)
    mode_key = mode.strip().lower()
    if mode_key not in MODE_NAME_TO_INT:
        raise ValueError(f"Invalid mode '{mode}'")
    mode_i = MODE_NAME_TO_INT[mode_key]

    if mask < -1 or mask > 7:
        raise ValueError("mask must be -1 (auto) or 0..7")
    if scale < 1 or scale > 100:
        raise ValueError("scale must be in 1..100")
    if border < 0 or border > 32:
        raise ValueError("border must be in 0..32")

    lib = _get_lib()

    opts = _SciQROptionsC(
        ec_level=ec_i,
        min_version=int(min_version),
        max_version=int(max_version),
        mask=int(mask),
        mode=mode_i,
    )
    mat = _SciQRMatrixC()
    rep = _SciQRReportC()

    c_data = ctypes.create_string_buffer(payload, len(payload)) if payload else ctypes.c_char_p(b"")
    rc = lib.sciqr_encode(c_data, len(payload), ctypes.byref(opts), ctypes.byref(mat), ctypes.byref(rep))
    if rc != 0:
        msg = lib.sciqr_status_str(rc).decode("utf-8", errors="replace")
        raise SciQRError(f"{msg} (code {rc}, payload={len(payload)} bytes, EC-{EC_INT_TO_NAME[ec_i]})")

    png_opts = _SciQRPngOptionsC(
        scale=int(scale),
        border=int(border),
        fg_r=int(fg[0]) & 0xFF,
        fg_g=int(fg[1]) & 0xFF,
        fg_b=int(fg[2]) & 0xFF,
        bg_r=int(bg[0]) & 0xFF,
        bg_g=int(bg[1]) & 0xFF,
        bg_b=int(bg[2]) & 0xFF,
    )

    out_ptr = ctypes.POINTER(ctypes.c_uint8)()
    out_len = ctypes.c_size_t(0)
    rc_png = lib.sciqr_encode_png_buffer(
        ctypes.byref(mat),
        ctypes.byref(png_opts),
        ctypes.byref(out_ptr),
        ctypes.byref(out_len),
    )
    if rc_png != 0:
        msg = lib.sciqr_status_str(rc_png).decode("utf-8", errors="replace")
        raise SciQRError(f"PNG encoding failed: {msg}")

    try:
        png_bytes = ctypes.string_at(out_ptr, out_len.value)
    finally:
        if out_ptr:
            lib.sciqr_free(ctypes.cast(out_ptr, ctypes.c_void_p))

    size = mat.size
    modules_flat = mat.modules[: size * size]
    matrix = [list(modules_flat[y * size : (y + 1) * size]) for y in range(size)]

    report = SciQRReport(
        version=rep.version,
        size=rep.size,
        ec_level=EC_INT_TO_NAME.get(rep.ec_level, "?"),
        mode=MODE_INT_TO_NAME.get(rep.mode, "?"),
        mask=rep.mask,
        mask_penalties=[int(rep.mask_penalties[i]) for i in range(8)],
        data_bytes=rep.data_bytes,
        data_codewords=rep.data_codewords,
        ec_codewords=rep.ec_codewords,
        total_codewords=rep.total_codewords,
        num_blocks=rep.num_blocks,
        capacity_bytes=rep.capacity_bytes,
        dark_modules=rep.dark_modules,
        total_modules=rep.total_modules,
        dark_ratio=round(float(rep.dark_ratio), 6),
        encode_time_us=round(float(rep.encode_time_us), 2),
    )
    return png_bytes, report, matrix


def render_terminal(matrix: List[List[int]], border: int = 2) -> str:
    """Render a QR matrix using crisp Unicode half-blocks with high-contrast ANSI colors."""
    size = len(matrix)
    if size == 0:
        return ""
    border = max(0, int(border))
    lines: List[str] = []

    def get(x: int, y: int) -> int:
        if 0 <= x < size and 0 <= y < size:
            return 1 if matrix[y][x] else 0
        return 0

    for y in range(-border, size + border, 2):
        row_chars: List[str] = ["\x1b[30;47m"]
        for x in range(-border, size + border):
            top = get(x, y)
            bot = get(x, y + 1) if (y + 1) < size + border else 0
            if top and bot:
                row_chars.append("█")
            elif top and not bot:
                row_chars.append("▀")
            elif not top and bot:
                row_chars.append("▄")
            else:
                row_chars.append(" ")
        row_chars.append("\x1b[0m")
        lines.append("".join(row_chars))
    return "\n".join(lines)
