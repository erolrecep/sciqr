from __future__ import annotations

import base64
import io
import json
import subprocess
import sys
from pathlib import Path

import pytest
from PIL import Image, ImageDraw

from sciqr import encode_qr, max_byte_capacity, sha256_hex
from sciqr.cbridge import SciQRError, engine_version
from sciqr.web import create_app

APP_ROOT = Path(__file__).resolve().parents[1]
NATIVE_CLI = APP_ROOT / "build" / "sciqr"


def _make_png_bytes(width: int, height: int, textured: bool = False) -> bytes:
    img = Image.new("RGB", (width, height), (255, 255, 255))
    draw = ImageDraw.Draw(img)
    if textured:
        for y in range(0, height, 8):
            for x in range(0, width, 8):
                c = ((x * 3) % 255, (y * 5) % 255, ((x + y) * 2) % 255)
                draw.rectangle([x, y, x + 7, y + 7], fill=c)
        draw.ellipse([width // 4, height // 4, 3 * width // 4, 3 * height // 4], outline=(0, 0, 0), width=4)
    else:
        draw.rectangle([2, 2, width - 3, height - 3], fill=(15, 98, 254))
    buf = io.BytesIO()
    img.save(buf, format="PNG")
    return buf.getvalue()


def test_cbridge_encode_and_png_valid():
    assert engine_version() == "1.0.0"
    assert max_byte_capacity("L") == 2953
    assert max_byte_capacity("M") == 2331
    assert max_byte_capacity("Q") == 1663
    assert max_byte_capacity("H") == 1273

    payload = b"https://doi.org/10.1038/s41586-020-2649-2"
    png_bytes, report, matrix = encode_qr(payload, ec="Q", scale=6, border=4)

    assert png_bytes.startswith(b"\x89PNG\r\n\x1a\n")
    with Image.open(io.BytesIO(png_bytes)) as img:
        expected = (report.size + 8) * 6
        assert img.size == (expected, expected)
        assert img.format == "PNG"

    assert len(matrix) == report.size
    assert report.ec_level == "Q"
    assert len(report.mask_penalties) == 8
    assert report.mask_penalties[report.mask] == min(report.mask_penalties)
    assert sha256_hex(b"abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"

    with pytest.raises(SciQRError):
        encode_qr(b"x" * 3000, ec="L")


def test_python_cli_url_txt_and_images(tmp_path: Path):
    # URL
    url_out = tmp_path / "url_qr.png"
    res = subprocess.run(
        [sys.executable, "-m", "sciqr.cli", "--no-open", "--no-ascii", "--json", "-o", str(url_out),
         "https://example.org/research?id=42"],
        capture_output=True, text=True, check=True,
    )
    doc = json.loads(res.stdout)
    assert doc["input_kind"] == "url"
    assert url_out.is_file()
    with Image.open(url_out) as img:
        assert img.format == "PNG"

    # Text file
    txt_file = tmp_path / "notes.txt"
    txt_file.write_text("Experiment #7: pH=7.4, T=37.0C\n", encoding="utf-8")
    txt_out = tmp_path / "notes_qr.png"
    res = subprocess.run(
        [sys.executable, "-m", "sciqr.cli", "--no-open", "--no-ascii", "--json", "-o", str(txt_out), str(txt_file)],
        capture_output=True, text=True, check=True,
    )
    doc = json.loads(res.stdout)
    assert doc["input_kind"] == "text-file"
    assert doc["strategy"] == "exact"
    assert txt_out.is_file()

    # Small image (lossless inline Data URI)
    small_img = tmp_path / "tiny.png"
    small_img.write_bytes(_make_png_bytes(16, 16, textured=False))
    small_out = tmp_path / "tiny_qr.png"
    res = subprocess.run(
        [sys.executable, "-m", "sciqr.cli", "--no-open", "--no-ascii", "--json", "-e", "L",
         "-o", str(small_out), str(small_img)],
        capture_output=True, text=True, check=True,
    )
    doc = json.loads(res.stdout)
    assert doc["input_kind"] == "image"
    assert doc["strategy"] == "inline-data-uri"
    assert small_out.is_file()

    # Large 800x600 image (adaptive Pillow compression into scannable Data URI)
    large_img = tmp_path / "microscopy.png"
    large_img.write_bytes(_make_png_bytes(800, 600, textured=True))
    assert large_img.stat().st_size > max_byte_capacity("L")
    large_out = tmp_path / "microscopy_qr.png"
    res = subprocess.run(
        [sys.executable, "-m", "sciqr.cli", "--no-open", "--no-ascii", "--json", "-e", "L",
         "-o", str(large_out), str(large_img)],
        capture_output=True, text=True, check=True,
    )
    doc = json.loads(res.stdout)
    assert doc["input_kind"] == "image"
    assert doc["strategy"] == "inline-compressed"
    assert doc["encoded_bytes"] <= max_byte_capacity("L")
    assert large_out.is_file()


def test_native_c_cli_url_txt_and_images(tmp_path: Path):
    assert NATIVE_CLI.is_file(), f"Missing native CLI at {NATIVE_CLI}"

    # URL
    url_out = tmp_path / "c_url.png"
    res = subprocess.run(
        [str(NATIVE_CLI), "--no-open", "--no-ascii", "--json", "-o", str(url_out), "https://example.org/c-cli"],
        capture_output=True, text=True, check=True,
    )
    doc = json.loads(res.stdout)
    assert doc["input_kind"] == "url"
    assert url_out.is_file()

    # Text file
    txt_file = tmp_path / "sample.txt"
    txt_file.write_text("C17 native encoder check\n", encoding="utf-8")
    txt_out = tmp_path / "c_txt.png"
    res = subprocess.run(
        [str(NATIVE_CLI), "--no-open", "--no-ascii", "--json", "-o", str(txt_out), str(txt_file)],
        capture_output=True, text=True, check=True,
    )
    doc = json.loads(res.stdout)
    assert doc["input_kind"] == "text-file"
    assert doc["strategy"] == "exact"

    # Small image -> inline Data URI
    small_img = tmp_path / "c_tiny.png"
    small_img.write_bytes(_make_png_bytes(16, 16, textured=False))
    small_out = tmp_path / "c_tiny_qr.png"
    res = subprocess.run(
        [str(NATIVE_CLI), "--no-open", "--no-ascii", "--json", "-e", "L", "-o", str(small_out), str(small_img)],
        capture_output=True, text=True, check=True,
    )
    doc = json.loads(res.stdout)
    assert doc["input_kind"] == "image"
    assert doc["strategy"] == "inline-data-uri"

    # Large image -> graceful metadata fallback with hint
    large_img = tmp_path / "c_large.png"
    large_img.write_bytes(_make_png_bytes(800, 600, textured=True))
    large_out = tmp_path / "c_large_qr.png"
    res = subprocess.run(
        [str(NATIVE_CLI), "--no-open", "--no-ascii", "--json", "-e", "M", "-o", str(large_out), str(large_img)],
        capture_output=True, text=True, check=True,
    )
    doc = json.loads(res.stdout)
    assert doc["input_kind"] == "image"
    assert doc["strategy"] == "metadata-fallback"
    assert "sciqr-py" in doc["note"]


def test_flask_web_app(tmp_path: Path):
    app = create_app({"TESTING": True, "UPLOAD_FOLDER": str(tmp_path / "uploads")})
    client = app.test_client()

    # Health & home page
    r = client.get("/api/health")
    assert r.status_code == 200
    assert r.get_json()["status"] == "ok"
    assert r.get_json()["max_capacity_l"] == 2953

    r = client.get("/")
    assert r.status_code == 200
    assert b"SciQR Workbench" in r.data

    # JSON URL generation with forced mask & custom colors
    r = client.post("/api/generate", json={
        "text": "https://doi.org/10.1038/s41586-020-2649-2",
        "ec": "Q",
        "mask": 3,
        "fg": "#0f62fe",
        "bg": "#ffffff",
        "scale": 6,
        "border": 4,
    })
    assert r.status_code == 200
    j = r.get_json()
    assert j["ok"] is True
    assert j["report"]["ec_level"] == "Q"
    assert j["report"]["mask"] == 3
    assert len(j["report"]["mask_penalties"]) == 8

    # Fetch PNG endpoint
    png_resp = client.get(j["png_url"])
    assert png_resp.status_code == 200
    assert png_resp.mimetype == "image/png"
    assert png_resp.data.startswith(b"\x89PNG\r\n\x1a\n")

    # Text file upload (exact)
    r = client.post(
        "/api/generate",
        data={
            "file": (io.BytesIO(b"Run 42: voltage=3.3V\n"), "run42.txt"),
            "ec": "M",
            "text_mode": "auto",
        },
        content_type="multipart/form-data",
    )
    assert r.status_code == 200
    assert r.get_json()["strategy"] == "exact"

    # Large image upload (inline compressed)
    large_bytes = _make_png_bytes(800, 600, textured=True)
    r = client.post(
        "/api/generate",
        data={
            "file": (io.BytesIO(large_bytes), "plot.png"),
            "ec": "L",
            "image_mode": "inline",
        },
        content_type="multipart/form-data",
    )
    assert r.status_code == 200
    j = r.get_json()
    assert j["strategy"] == "inline-compressed"
    assert j["payload_preview"].startswith("data:image/")

    # Image upload (metadata mode)
    r = client.post(
        "/api/generate",
        data={
            "file": (io.BytesIO(large_bytes), "plot_meta.png"),
            "ec": "M",
            "image_mode": "metadata",
        },
        content_type="multipart/form-data",
    )
    assert r.status_code == 200
    j = r.get_json()
    assert j["strategy"] == "metadata"
    meta = json.loads(j["payload_preview"])
    assert meta["width"] == 800 and meta["height"] == 600

    # Image upload (hosted full-res link mode)
    r = client.post(
        "/api/generate",
        data={
            "file": (io.BytesIO(large_bytes), "fullres.png"),
            "ec": "M",
            "image_mode": "hosted",
        },
        content_type="multipart/form-data",
    )
    assert r.status_code == 200
    j = r.get_json()
    assert j["strategy"] == "hosted-link"
    assert j["hosted_url"] is not None
    rel_path = "/" + j["hosted_url"].split("/", 3)[3]
    hosted_resp = client.get(rel_path)
    assert hosted_resp.status_code == 200
    assert hosted_resp.data == large_bytes

    # Error handling: empty input
    r = client.post("/api/generate", data={"text": ""}, content_type="multipart/form-data")
    assert r.status_code == 400
    assert r.get_json()["ok"] is False

    # Non-JS HTML form fallback
    r = client.post("/generate", data={"text": "https://example.org/form", "ec": "M"})
    assert r.status_code == 200
    assert b"data:image/png;base64," in r.data

    # Path traversal protection
    assert client.get("/files/nothex/plot.png").status_code == 404
    assert client.get("/qr/nothex.png").status_code == 404

    # Verify adaptive image data URI round-trips cleanly via inputs.prepare_file_bytes
    from sciqr.inputs import prepare_file_bytes
    prep = prepare_file_bytes("check.png", large_bytes, ec="L", image_mode="inline")
    assert prep.payload_bytes.startswith(b"data:image/")
    b64_part = prep.payload_bytes.split(b",", 1)[1]
    decoded_img_bytes = base64.b64decode(b64_part)
    with Image.open(io.BytesIO(decoded_img_bytes)) as img:
        assert img.width > 0 and img.height > 0
