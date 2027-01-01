import assert from "node:assert/strict";
import fs from "node:fs";
import createSciQR from "../web_wasm/sciqr_wasm.js";

const mod = await createSciQR();

assert.equal(mod.UTF8ToString(mod._sciqr_wasm_version()), "1.0.0");
assert.equal(mod._sciqr_wasm_max_capacity(0), 2953);
assert.equal(mod._sciqr_wasm_max_capacity(1), 2331);
assert.equal(mod._sciqr_wasm_max_capacity(2), 1663);
assert.equal(mod._sciqr_wasm_max_capacity(3), 1273);

const enc = new TextEncoder();

// Verify FIPS 180-4 SHA-256 vector for "abc"
const abc = enc.encode("abc");
const abcPtr = mod._sciqr_wasm_alloc(abc.length);
mod.HEAPU8.set(abc, abcPtr);
const sha = mod.UTF8ToString(mod._sciqr_wasm_sha256_hex(abcPtr, abc.length));
mod._sciqr_wasm_free(abcPtr);
assert.equal(sha, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

// Encode URL into PNG bytes
const url = "https://erolrecep.github.io/sciqr/app/";
const bytes = enc.encode(url);
const ptr = mod._sciqr_wasm_alloc(bytes.length);
mod.HEAPU8.set(bytes, ptr);
const rc = mod._sciqr_wasm_encode(ptr, bytes.length, 1, -1, 10, 4, 0x000000, 0xffffff);
mod._sciqr_wasm_free(ptr);
assert.equal(rc, 0);

const report = JSON.parse(mod.UTF8ToString(mod._sciqr_wasm_report_json()));
assert.equal(report.ec_level, "M");
assert.equal(report.mode, "Byte");
assert.equal(report.mask_penalties.length, 8);
assert.equal(report.mask_penalties[report.mask], Math.min(...report.mask_penalties));

const pngPtr = mod._sciqr_wasm_png_ptr();
const pngLen = mod._sciqr_wasm_png_len();
assert.ok(pngLen > 100);
const pngBytes = mod.HEAPU8.slice(pngPtr, pngPtr + pngLen);
assert.deepEqual(Array.from(pngBytes.slice(0, 8)), [137, 80, 78, 71, 13, 10, 26, 10]);

fs.writeFileSync("/tmp/sciqr_wasm_test.png", pngBytes);
console.log("WASM checks passed:", JSON.stringify({
  version: report.version,
  size: report.size,
  mask: report.mask,
  png_bytes: pngLen,
  encode_time_us: report.encode_time_us,
}));
