"""Unified input pipeline for URLs, text files, and scientific images."""

from __future__ import annotations

import base64
import configparser
import io
import json
import mimetypes
import plistlib
from dataclasses import dataclass
from pathlib import Path
from typing import Optional
from urllib.parse import urlparse

from PIL import Image, ImageOps

from .cbridge import max_byte_capacity, sha256_hex

IMAGE_EXTS = {
    ".png",
    ".jpg",
    ".jpeg",
    ".webp",
    ".gif",
    ".bmp",
    ".tif",
    ".tiff",
    ".svg",
}

URL_SCHEMES = ("http://", "https://", "ftp://", "mailto:", "doi:")


class PayloadTooLargeError(ValueError):
    """Raised when a payload exceeds QR capacity for the chosen EC level."""


@dataclass
class PreparedInput:
    payload_bytes: bytes
    input_kind: str        # "url", "text", "text-file", "image", "file"
    strategy: str          # "exact", "url-extracted", "inline-data-uri", "inline-compressed", "metadata", "truncated", "raw-bytes", "hosted-link"
    original_size: int
    encoded_size: int
    sha256: str
    summary: str
    filename: Optional[str] = None
    mime_type: Optional[str] = None
    preview_data_uri: Optional[str] = None
    width: Optional[int] = None
    height: Optional[int] = None
    note: str = ""


def _guess_image_mime(filename: str, raw: bytes) -> Optional[str]:
    if raw.startswith(b"\x89PNG\r\n\x1a\n"):
        return "image/png"
    if raw.startswith(b"\xff\xd8\xff"):
        return "image/jpeg"
    if raw.startswith((b"GIF87a", b"GIF89a")):
        return "image/gif"
    if len(raw) >= 12 and raw[:4] == b"RIFF" and raw[8:12] == b"WEBP":
        return "image/webp"
    if raw.startswith(b"BM"):
        return "image/bmp"
    if raw.startswith((b"II*\x00", b"MM\x00*")):
        return "image/tiff"
    ext = Path(filename).suffix.lower()
    if ext == ".svg":
        return "image/svg+xml"
    if ext in IMAGE_EXTS:
        guessed, _ = mimetypes.guess_type(filename)
        return guessed or "image/octet-stream"
    return None


def _is_url(value: str) -> bool:
    s = value.strip()
    low = s.lower()
    if any(low.startswith(scheme) for scheme in URL_SCHEMES):
        return True
    parsed = urlparse(s)
    return bool(parsed.scheme and parsed.netloc)


def _extract_shortcut_url(filename: str, raw: bytes) -> Optional[str]:
    ext = Path(filename).suffix.lower()
    if ext == ".url":
        text = raw.decode("utf-8", errors="replace")
        cp = configparser.ConfigParser()
        try:
            cp.read_string(text)
            if cp.has_option("InternetShortcut", "URL"):
                return cp.get("InternetShortcut", "URL").strip()
        except configparser.Error:
            pass
        for line in text.splitlines():
            if line.lower().startswith("url="):
                return line.split("=", 1)[1].strip()
    elif ext == ".webloc":
        try:
            data = plistlib.loads(raw)
            if isinstance(data, dict) and isinstance(data.get("URL"), str):
                return data["URL"].strip()
        except Exception:
            pass
    return None


def _utf8_safe_truncate(raw: bytes, max_bytes: int, suffix: bytes = b"...[truncated]") -> bytes:
    if len(raw) <= max_bytes:
        return raw
    budget = max(0, max_bytes - len(suffix))
    text = raw[:budget].decode("utf-8", errors="ignore")
    trimmed = text.encode("utf-8")
    while len(trimmed) > budget and text:
        text = text[:-1]
        trimmed = text.encode("utf-8")
    return trimmed + suffix


def _compress_image_to_data_uri(
    raw: bytes,
    mime: str,
    target_budget: int,
) -> tuple[Optional[str], Optional[int], Optional[int], bool]:
    """Return (data_uri, orig_w, orig_h, was_compressed)."""
    orig_uri = f"data:{mime};base64,{base64.b64encode(raw).decode('ascii')}"
    orig_w: Optional[int] = None
    orig_h: Optional[int] = None

    if mime == "image/svg+xml":
        if len(orig_uri.encode("ascii")) <= target_budget:
            return orig_uri, None, None, False
        return None, None, None, False

    try:
        with Image.open(io.BytesIO(raw)) as img:
            img = ImageOps.exif_transpose(img)
            orig_w, orig_h = img.size

            # Lossless original if it already fits inside the QR budget.
            if len(orig_uri.encode("ascii")) <= target_budget:
                return orig_uri, orig_w, orig_h, False

            # Flatten alpha onto white for JPEG fallback.
            if img.mode in ("RGBA", "LA") or (img.mode == "P" and "transparency" in img.info):
                rgba = img.convert("RGBA")
                bg = Image.new("RGB", rgba.size, (255, 255, 255))
                bg.paste(rgba, mask=rgba.split()[3])
                rgb = bg
            else:
                rgb = img.convert("RGB")

            max_dims = [128, 96, 80, 64, 56, 48, 40, 32, 24, 16]
            qualities = [75, 60, 45, 35, 25, 18, 12]

            best_uri: Optional[str] = None
            for fmt, out_mime in (("WEBP", "image/webp"), ("JPEG", "image/jpeg")):
                for dim in max_dims:
                    work = rgb.copy()
                    work.thumbnail((dim, dim), Image.Resampling.LANCZOS)
                    for q in qualities:
                        buf = io.BytesIO()
                        save_kwargs = {"format": fmt, "quality": q}
                        if fmt == "WEBP":
                            save_kwargs["method"] = 4
                        else:
                            save_kwargs["optimize"] = True
                        work.save(buf, **save_kwargs)
                        b64 = base64.b64encode(buf.getvalue()).decode("ascii")
                        uri = f"data:{out_mime};base64,{b64}"
                        if len(uri) <= target_budget:
                            return uri, orig_w, orig_h, True
                        best_uri = uri if best_uri is None or len(uri) < len(best_uri) else best_uri
            return None, orig_w, orig_h, True
    except Exception:
        if len(orig_uri.encode("ascii")) <= target_budget:
            return orig_uri, orig_w, orig_h, False
        return None, orig_w, orig_h, False


def prepare_url_or_text(text: str, ec: str = "M") -> PreparedInput:
    raw = text.encode("utf-8")
    digest = sha256_hex(raw)
    max_cap = max_byte_capacity(ec)
    if len(raw) > max_cap:
        raise PayloadTooLargeError(
            f"Input payload ({len(raw)} bytes) exceeds EC-{ec.upper()} max capacity ({max_cap} bytes)."
        )
    kind = "url" if _is_url(text) else "text"
    return PreparedInput(
        payload_bytes=raw,
        input_kind=kind,
        strategy="exact",
        original_size=len(raw),
        encoded_size=len(raw),
        sha256=digest,
        summary=f"{kind.upper()} ({len(raw)} bytes)",
    )


def prepare_file_bytes(
    filename: str,
    raw: bytes,
    ec: str = "M",
    image_mode: str = "inline",
    text_mode: str = "auto",
    max_fill: bool = False,
) -> PreparedInput:
    digest = sha256_hex(raw)
    max_cap = max_byte_capacity(ec)
    safe_name = Path(filename).name

    # Shortcut URL files
    if Path(safe_name).suffix.lower() in (".url", ".webloc"):
        extracted = _extract_shortcut_url(safe_name, raw)
        if extracted:
            p = extracted.encode("utf-8")
            if len(p) <= max_cap:
                return PreparedInput(
                    payload_bytes=p,
                    input_kind="url",
                    strategy="url-extracted",
                    original_size=len(raw),
                    encoded_size=len(p),
                    sha256=digest,
                    summary=f"Shortcut URL: {extracted}",
                    filename=safe_name,
                )

    mime = _guess_image_mime(safe_name, raw)
    if mime is not None:
        orig_w: Optional[int] = None
        orig_h: Optional[int] = None
        if mime != "image/svg+xml":
            try:
                with Image.open(io.BytesIO(raw)) as img:
                    orig_w, orig_h = img.size
            except Exception:
                pass

        if image_mode == "raw":
            if len(raw) > max_cap:
                raise PayloadTooLargeError(
                    f"Raw image ({len(raw)} bytes) exceeds EC-{ec.upper()} max capacity ({max_cap} bytes)."
                )
            return PreparedInput(
                payload_bytes=raw,
                input_kind="image",
                strategy="raw-bytes",
                original_size=len(raw),
                encoded_size=len(raw),
                sha256=digest,
                summary=f"Image raw bytes ({safe_name}, {len(raw)} B)",
                filename=safe_name,
                mime_type=mime,
                width=orig_w,
                height=orig_h,
            )

        if image_mode == "metadata":
            meta = {
                "type": "image",
                "file": safe_name,
                "mime": mime,
                "width": orig_w,
                "height": orig_h,
                "bytes": len(raw),
                "sha256": digest,
            }
            payload = json.dumps(meta, separators=(",", ":")).encode("utf-8")
            return PreparedInput(
                payload_bytes=payload,
                input_kind="image",
                strategy="metadata",
                original_size=len(raw),
                encoded_size=len(payload),
                sha256=digest,
                summary=f"Image metadata ({safe_name}, {orig_w}x{orig_h}, {len(raw)} B)",
                filename=safe_name,
                mime_type=mime,
                width=orig_w,
                height=orig_h,
            )

        # Default: inline Data URI with adaptive Pillow compression
        budget = max_cap if max_fill else min(max_cap, 2200)
        uri, w, h, compressed = _compress_image_to_data_uri(raw, mime, budget)
        if uri is not None:
            payload = uri.encode("ascii")
            strategy = "inline-compressed" if compressed else "inline-data-uri"
            note = (
                f"Adaptively compressed {orig_w or w}x{orig_h or h} image ({len(raw):,} B) "
                f"into a scannable {len(payload):,} B Data URI."
                if compressed
                else "Embedded lossless original image as self-contained Data URI."
            )
            return PreparedInput(
                payload_bytes=payload,
                input_kind="image",
                strategy=strategy,
                original_size=len(raw),
                encoded_size=len(payload),
                sha256=digest,
                summary=f"Image Data URI ({safe_name}, {len(payload)} B)",
                filename=safe_name,
                mime_type=mime,
                preview_data_uri=uri,
                width=w,
                height=h,
                note=note,
            )

        # If even tiny WebP/JPEG exceeded budget, retry against full max_cap if not already
        if not max_fill and budget < max_cap:
            uri, w, h, compressed = _compress_image_to_data_uri(raw, mime, max_cap)
            if uri is not None:
                payload = uri.encode("ascii")
                return PreparedInput(
                    payload_bytes=payload,
                    input_kind="image",
                    strategy="inline-compressed",
                    original_size=len(raw),
                    encoded_size=len(payload),
                    sha256=digest,
                    summary=f"Image Data URI ({safe_name}, {len(payload)} B)",
                    filename=safe_name,
                    mime_type=mime,
                    preview_data_uri=uri,
                    width=w,
                    height=h,
                    note=f"Compressed image into a {len(payload):,} B Data URI (full EC-{ec.upper()} budget).",
                )

        # Final graceful fallback to provenance metadata JSON
        meta = {
            "type": "image",
            "file": safe_name,
            "mime": mime,
            "width": w,
            "height": h,
            "bytes": len(raw),
            "sha256": digest,
        }
        payload = json.dumps(meta, separators=(",", ":")).encode("utf-8")
        return PreparedInput(
            payload_bytes=payload,
            input_kind="image",
            strategy="metadata-fallback",
            original_size=len(raw),
            encoded_size=len(payload),
            sha256=digest,
            summary=f"Image metadata fallback ({safe_name})",
            filename=safe_name,
            mime_type=mime,
            width=w,
            height=h,
            note="Could not fit compressed Data URI in chosen EC budget; encoded SHA-256 provenance JSON.",
        )

    # Text / general file
    if text_mode == "metadata":
        try:
            text_dec = raw.decode("utf-8")
            lines = text_dec.count("\n") + (1 if text_dec and not text_dec.endswith("\n") else 0)
            excerpt = text_dec.strip().replace("\r", " ")[:120]
        except UnicodeDecodeError:
            lines = 0
            excerpt = ""
        meta = {
            "type": "file",
            "file": safe_name,
            "bytes": len(raw),
            "lines": lines,
            "sha256": digest,
        }
        if excerpt:
            meta["excerpt"] = excerpt
        payload = json.dumps(meta, separators=(",", ":")).encode("utf-8")
        return PreparedInput(
            payload_bytes=payload,
            input_kind="text-file",
            strategy="metadata",
            original_size=len(raw),
            encoded_size=len(payload),
            sha256=digest,
            summary=f"File metadata ({safe_name}, {len(raw)} B)",
            filename=safe_name,
        )

    if text_mode == "truncate":
        payload = _utf8_safe_truncate(raw, max_cap)
        was_trunc = len(payload) != len(raw)
        return PreparedInput(
            payload_bytes=payload,
            input_kind="text-file",
            strategy="truncated" if was_trunc else "exact",
            original_size=len(raw),
            encoded_size=len(payload),
            sha256=digest,
            summary=f"Text file ({safe_name}, {len(payload)} B)",
            filename=safe_name,
            note=f"Truncated from {len(raw):,} B to fit EC-{ec.upper()} capacity." if was_trunc else "",
        )

    # text_mode == "auto"
    if len(raw) > max_cap:
        raise PayloadTooLargeError(
            f"File '{safe_name}' ({len(raw)} bytes) exceeds EC-{ec.upper()} max capacity "
            f"({max_cap} bytes). Use --text-mode metadata, --text-mode truncate, or lower EC (-e L)."
        )
    return PreparedInput(
        payload_bytes=raw,
        input_kind="text-file",
        strategy="exact",
        original_size=len(raw),
        encoded_size=len(raw),
        sha256=digest,
        summary=f"Text file ({safe_name}, {len(raw)} B)",
        filename=safe_name,
    )


def prepare_input(
    value: str,
    ec: str = "M",
    image_mode: str = "inline",
    text_mode: str = "auto",
    max_fill: bool = False,
) -> tuple[PreparedInput, bool]:
    """Resolve a CLI string argument (file path vs URL/text). Returns (PreparedInput, is_file)."""
    candidate = Path(value)
    if candidate.exists() and candidate.is_file():
        raw = candidate.read_bytes()
        return (
            prepare_file_bytes(
                candidate.name,
                raw,
                ec=ec,
                image_mode=image_mode,
                text_mode=text_mode,
                max_fill=max_fill,
            ),
            True,
        )
    return prepare_url_or_text(value, ec=ec), False
