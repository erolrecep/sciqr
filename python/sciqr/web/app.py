"""Flask web interface for SciQR scientific QR generation and analysis."""

from __future__ import annotations

import base64
import json
import os
import re
import secrets
from collections import OrderedDict
from pathlib import Path
from typing import Any, Dict, Optional, Tuple

from flask import (
    Flask,
    Response,
    abort,
    jsonify,
    render_template,
    request,
    send_from_directory,
    url_for,
)
from werkzeug.utils import secure_filename

from ..cbridge import SciQRError, encode_qr, engine_version, max_byte_capacity, sha256_hex
from ..inputs import (
    IMAGE_EXTS,
    PayloadTooLargeError,
    PreparedInput,
    prepare_file_bytes,
    prepare_url_or_text,
)

_MAX_CACHED_PNGS = 64
_HEX_ID_RE = re.compile(r"^[0-9a-f]{16}$")


def _parse_color(raw: Optional[str], fallback: Tuple[int, int, int]) -> Tuple[int, int, int]:
    if not raw:
        return fallback
    s = raw.strip().lstrip("#")
    if len(s) != 6:
        return fallback
    try:
        return (int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16))
    except ValueError:
        return fallback


def _clamp_int(raw: Any, default: int, lo: int, hi: int) -> int:
    try:
        v = int(raw)
    except (TypeError, ValueError):
        return default
    return max(lo, min(hi, v))


def _save_hosted_file(upload_root: Path, filename: str, raw: bytes) -> Tuple[str, str]:
    file_id = secrets.token_hex(8)  # 16 lowercase hex chars
    safe_name = secure_filename(filename) or "artifact.bin"
    dest_dir = upload_root / file_id
    dest_dir.mkdir(parents=True, exist_ok=True)
    (dest_dir / safe_name).write_bytes(raw)
    return file_id, safe_name


def _build_payload_preview(prepared: PreparedInput) -> str:
    if prepared.strategy.startswith("inline-"):
        text = prepared.payload_bytes.decode("ascii", errors="replace")
        return text[:160] + ("..." if len(text) > 160 else "")
    try:
        text = prepared.payload_bytes.decode("utf-8")
        return text[:600] + ("..." if len(text) > 600 else "")
    except UnicodeDecodeError:
        return f"<binary payload: {len(prepared.payload_bytes)} bytes>"


def create_app(test_config: Optional[Dict[str, Any]] = None) -> Flask:
    app = Flask(__name__)
    default_uploads = os.environ.get("UPLOAD_FOLDER") or str(
        Path(__file__).resolve().parents[3] / "web_uploads"
    )
    app.config.from_mapping(
        MAX_CONTENT_LENGTH=16 * 1024 * 1024,  # 16 MiB
        UPLOAD_FOLDER=default_uploads,
    )
    if test_config:
        app.config.update(test_config)

    upload_root = Path(app.config["UPLOAD_FOLDER"])
    upload_root.mkdir(parents=True, exist_ok=True)

    # Bounded in-memory LRU cache mapping qr_id -> (png_bytes, download_name)
    png_cache: OrderedDict[str, Tuple[bytes, str]] = OrderedDict()

    def cache_png(png_bytes: bytes, download_name: str) -> str:
        qr_id = secrets.token_hex(8)
        png_cache[qr_id] = (png_bytes, download_name)
        png_cache.move_to_end(qr_id)
        while len(png_cache) > _MAX_CACHED_PNGS:
            png_cache.popitem(last=False)
        return qr_id

    def handle_generation(
        text_input: str,
        uploaded_file: Any,
        ec: str,
        mask_raw: str,
        image_mode: str,
        text_mode: str,
        scale: int,
        border: int,
        fg_hex: str,
        bg_hex: str,
        base_url: str,
    ) -> Dict[str, Any]:
        ec = ec.strip().upper()
        if ec not in ("L", "M", "Q", "H"):
            raise ValueError(f"Invalid EC level '{ec}'")

        mask = -1
        if mask_raw not in ("", "auto", "-1", None):
            mask = _clamp_int(mask_raw, -1, 0, 7)

        fg = _parse_color(fg_hex, (0, 0, 0))
        bg = _parse_color(bg_hex, (255, 255, 255))

        hosted_url: Optional[str] = None
        download_name = "sciqr_output.png"

        has_file = uploaded_file is not None and getattr(uploaded_file, "filename", "")
        if has_file:
            orig_name = uploaded_file.filename
            raw = uploaded_file.read()
            if not raw:
                raise ValueError("Uploaded file is empty.")
            safe_stem = Path(secure_filename(orig_name) or "file").stem
            download_name = f"{safe_stem}_qr.png"

            ext = Path(orig_name).suffix.lower()
            is_img = ext in IMAGE_EXTS or (getattr(uploaded_file, "mimetype", "") or "").startswith("image/")
            selected_strategy = image_mode if is_img else text_mode

            if selected_strategy == "hosted":
                file_id, safe_name = _save_hosted_file(upload_root, orig_name, raw)
                rel = url_for("serve_hosted_file", file_id=file_id, filename=safe_name)
                hosted_url = f"{base_url.rstrip('/')}{rel}"
                digest = sha256_hex(raw)
                payload_bytes = hosted_url.encode("utf-8")
                prepared = PreparedInput(
                    payload_bytes=payload_bytes,
                    input_kind="image" if is_img else "text-file",
                    strategy="hosted-link",
                    original_size=len(raw),
                    encoded_size=len(payload_bytes),
                    sha256=digest,
                    summary=f"Hosted full-res link ({safe_name}, {len(raw):,} B)",
                    filename=safe_name,
                    mime_type=getattr(uploaded_file, "mimetype", None),
                    note=f"Full original file stored locally and linked at {hosted_url}.",
                )
            else:
                prepared = prepare_file_bytes(
                    orig_name,
                    raw,
                    ec=ec,
                    image_mode=image_mode if is_img else "inline",
                    text_mode=text_mode if not is_img else "auto",
                )
        else:
            if not text_input or not text_input.strip():
                raise ValueError("Provide a URL/text string or upload a text or image file.")
            prepared = prepare_url_or_text(text_input.strip(), ec=ec)

        png_bytes, report, _ = encode_qr(
            prepared.payload_bytes,
            ec=ec,
            mask=mask,
            scale=scale,
            border=border,
            fg=fg,
            bg=bg,
        )
        qr_id = cache_png(png_bytes, download_name)
        png_data_url = f"data:image/png;base64,{base64.b64encode(png_bytes).decode('ascii')}"

        return {
            "ok": True,
            "qr_id": qr_id,
            "png_url": url_for("serve_qr_png", qr_id=qr_id),
            "download_url": url_for("serve_qr_png", qr_id=qr_id, download=1),
            "png_data_url": png_data_url,
            "png_bytes": len(png_bytes),
            "hosted_url": hosted_url,
            "input_kind": prepared.input_kind,
            "strategy": prepared.strategy,
            "original_bytes": prepared.original_size,
            "encoded_bytes": prepared.encoded_size,
            "sha256": prepared.sha256,
            "summary": prepared.summary,
            "filename": prepared.filename,
            "payload_preview": _build_payload_preview(prepared),
            "note": prepared.note,
            "report": report.to_dict(),
        }

    @app.get("/")
    def index() -> str:
        return render_template(
            "index.html",
            engine_version=engine_version(),
            capacities={ec: max_byte_capacity(ec) for ec in ("L", "M", "Q", "H")},
            result=None,
            error=None,
        )

    @app.get("/api/health")
    def api_health() -> Response:
        return jsonify(
            {
                "status": "ok",
                "c_engine_version": engine_version(),
                "max_capacity_l": max_byte_capacity("L"),
                "max_capacity_m": max_byte_capacity("M"),
                "max_capacity_q": max_byte_capacity("Q"),
                "max_capacity_h": max_byte_capacity("H"),
            }
        )

    @app.post("/api/generate")
    def api_generate() -> Tuple[Response, int]:
        try:
            if request.is_json:
                data = request.get_json(silent=True) or {}
                res = handle_generation(
                    text_input=str(data.get("text", data.get("url", ""))),
                    uploaded_file=None,
                    ec=str(data.get("ec", "M")),
                    mask_raw=str(data.get("mask", "auto")),
                    image_mode=str(data.get("image_mode", "inline")),
                    text_mode=str(data.get("text_mode", "auto")),
                    scale=_clamp_int(data.get("scale"), 10, 2, 32),
                    border=_clamp_int(data.get("border"), 4, 0, 12),
                    fg_hex=str(data.get("fg", "#000000")),
                    bg_hex=str(data.get("bg", "#ffffff")),
                    base_url=request.host_url,
                )
            else:
                uploaded = request.files.get("file")
                res = handle_generation(
                    text_input=request.form.get("text", ""),
                    uploaded_file=uploaded,
                    ec=request.form.get("ec", "M"),
                    mask_raw=request.form.get("mask", "auto"),
                    image_mode=request.form.get("image_mode", "inline"),
                    text_mode=request.form.get("text_mode", "auto"),
                    scale=_clamp_int(request.form.get("scale"), 10, 2, 32),
                    border=_clamp_int(request.form.get("border"), 4, 0, 12),
                    fg_hex=request.form.get("fg", "#000000"),
                    bg_hex=request.form.get("bg", "#ffffff"),
                    base_url=request.host_url,
                )
            return jsonify(res), 200
        except (PayloadTooLargeError, SciQRError, ValueError) as exc:
            return jsonify({"ok": False, "error": str(exc)}), 400
        except Exception as exc:
            return jsonify({"ok": False, "error": f"Internal error: {exc}"}), 500

    @app.post("/generate")
    def form_generate() -> Tuple[str, int]:
        try:
            uploaded = request.files.get("file")
            res = handle_generation(
                text_input=request.form.get("text", ""),
                uploaded_file=uploaded,
                ec=request.form.get("ec", "M"),
                mask_raw=request.form.get("mask", "auto"),
                image_mode=request.form.get("image_mode", "inline"),
                text_mode=request.form.get("text_mode", "auto"),
                scale=_clamp_int(request.form.get("scale"), 10, 2, 32),
                border=_clamp_int(request.form.get("border"), 4, 0, 12),
                fg_hex=request.form.get("fg", "#000000"),
                bg_hex=request.form.get("bg", "#ffffff"),
                base_url=request.host_url,
            )
            return (
                render_template(
                    "index.html",
                    engine_version=engine_version(),
                    capacities={ec: max_byte_capacity(ec) for ec in ("L", "M", "Q", "H")},
                    result=res,
                    error=None,
                ),
                200,
            )
        except (PayloadTooLargeError, SciQRError, ValueError) as exc:
            return (
                render_template(
                    "index.html",
                    engine_version=engine_version(),
                    capacities={ec: max_byte_capacity(ec) for ec in ("L", "M", "Q", "H")},
                    result=None,
                    error=str(exc),
                ),
                400,
            )

    @app.get("/qr/<qr_id>.png")
    def serve_qr_png(qr_id: str) -> Response:
        if not _HEX_ID_RE.match(qr_id):
            abort(404)
        entry = png_cache.get(qr_id)
        if entry is None:
            abort(404)
        png_cache.move_to_end(qr_id)
        png_bytes, download_name = entry
        headers = {}
        if request.args.get("download") == "1":
            headers["Content-Disposition"] = f'attachment; filename="{download_name}"'
        return Response(png_bytes, mimetype="image/png", headers=headers)

    @app.get("/files/<file_id>/<filename>")
    def serve_hosted_file(file_id: str, filename: str) -> Response:
        if not _HEX_ID_RE.match(file_id):
            abort(404)
        safe_name = secure_filename(filename)
        if not safe_name or safe_name != filename:
            abort(404)
        target_dir = upload_root / file_id
        if not (target_dir / safe_name).is_file():
            abort(404)
        return send_from_directory(str(target_dir), safe_name)

    return app


def main() -> None:
    port = int(os.environ.get("SCIQR_PORT", "5050"))
    host = os.environ.get("SCIQR_HOST", "127.0.0.1")
    app = create_app()
    app.run(host=host, port=port, debug=False)


if __name__ == "__main__":
    main()
