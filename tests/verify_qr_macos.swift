import CoreImage
import Foundation

// Independent Apple CoreImage QR decoder oracle.
// Usage: swift tests/verify_qr_macos.swift [path_to_sciqr_cli]

let fm = FileManager.default
let scriptDir = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
let appDir = scriptDir.deletingLastPathComponent()
let cliPath = CommandLine.arguments.count > 1
    ? CommandLine.arguments[1]
    : appDir.appendingPathComponent("build/sciqr").path

guard fm.fileExists(atPath: cliPath) else {
    fputs("Error: CLI binary not found at \(cliPath). Run `make all` first.\n", stderr)
    exit(1)
}

guard let detector = CIDetector(
    ofType: CIDetectorTypeQRCode,
    context: nil,
    options: [CIDetectorAccuracy: CIDetectorAccuracyHigh]
) else {
    fputs("Error: Could not create CIDetectorTypeQRCode.\n", stderr)
    exit(1)
}

func decodeQR(pngURL: URL) -> String? {
    guard let ciImage = CIImage(contentsOf: pngURL) else { return nil }
    let features = detector.features(in: ciImage)
    for f in features {
        if let q = f as? CIQRCodeFeature, let msg = q.messageString {
            return msg
        }
    }
    return nil
}

// Also allow direct C library calls via tiny C helper or via CLI + temp dir.
// For maximum fidelity across all 40 versions x 4 EC levels, we invoke a tiny
// compiled test generator in /tmp that calls libsciqr directly.
let tmpDir = fm.temporaryDirectory.appendingPathComponent("sciqr_oracle_\(UUID().uuidString)")
try fm.createDirectory(at: tmpDir, withIntermediateDirectories: true)
defer { try? fm.removeItem(at: tmpDir) }

let genSrc = tmpDir.appendingPathComponent("gen_oracle.c")
let genBin = tmpDir.appendingPathComponent("gen_oracle")

let cSource = """
#include "sciqr.h"
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    const char *out_dir = argv[1];
    FILE *manifest = fopen(argv[2], "w");
    if (!manifest) return 1;

    char path[1024];
    char payload[3000];
    static const char *EC_NAMES[4] = {"L", "M", "Q", "H"};

    /* 1. All 40 versions x 4 EC levels (160 PNGs) using exact ASCII payloads */
    for (int ec = 0; ec < 4; ec++) {
        for (int v = 1; v <= 40; v++) {
            int cap = sciqr_max_byte_capacity(v, ec);
            int len = cap;
            for (int i = 0; i < len; i++) {
                payload[i] = (char)('a' + ((i * 7 + v + ec) % 26));
            }
            payload[len] = '\\0';

            SciQR_Options opts = {
                .ec_level = ec, .min_version = v, .max_version = v,
                .mask = -1, .mode = SCIQR_MODE_BYTE
            };
            SciQR_Matrix qr;
            if (sciqr_encode((const uint8_t *)payload, (size_t)len, &opts, &qr, NULL) != SCIQR_OK) {
                fprintf(stderr, "Encode failed for V%d-%s\\n", v, EC_NAMES[ec]);
                return 2;
            }
            int scale = (v >= 30) ? 4 : ((v >= 15) ? 5 : 8);
            SciQR_PngOptions png = {
                .scale = scale, .border = 4,
                .fg_r = 0, .fg_g = 0, .fg_b = 0,
                .bg_r = 255, .bg_g = 255, .bg_b = 255
            };
            snprintf(path, sizeof(path), "%s/v%02d_%s.png", out_dir, v, EC_NAMES[ec]);
            if (sciqr_write_png_file(&qr, path, &png) != SCIQR_OK) {
                fprintf(stderr, "PNG write failed for V%d-%s\\n", v, EC_NAMES[ec]);
                return 3;
            }
            fprintf(manifest, "V%02d-%s\\t%s\\t%s\\n", v, EC_NAMES[ec], path, payload);
        }
    }

    /* 2. All 3 modes (Numeric, Alphanumeric, Byte UTF-8) */
    const char *mode_labels[3] = {"MODE-NUM", "MODE-ALPHA", "MODE-UTF8"};
    const char *mode_data[3] = {
        "31415926535897932384626433832795",
        "HTTPS://EXAMPLE.ORG/DOI/10.1038/NATURE-2026",
        "Scientific sample: λ=532nm, ΔT=12.5°C, μ=0.42"
    };
    for (int i = 0; i < 3; i++) {
        SciQR_Matrix qr;
        SciQR_Options opts = {.ec_level = SCIQR_ECC_MEDIUM, .min_version = 1, .max_version = 40, .mask = -1, .mode = SCIQR_MODE_AUTO};
        if (sciqr_encode((const uint8_t *)mode_data[i], strlen(mode_data[i]), &opts, &qr, NULL) != SCIQR_OK) return 4;
        SciQR_PngOptions png = {.scale = 8, .border = 4, .fg_r = 0, .fg_g = 0, .fg_b = 0, .bg_r = 255, .bg_g = 255, .bg_b = 255};
        snprintf(path, sizeof(path), "%s/mode_%d.png", out_dir, i);
        if (sciqr_write_png_file(&qr, path, &png) != SCIQR_OK) return 5;
        fprintf(manifest, "%s\\t%s\\t%s\\n", mode_labels[i], path, mode_data[i]);
    }

    /* 3. All 8 forced masks */
    const char *mask_payload = "https://doi.org/10.1038/s41586-020-2649-2";
    for (int m = 0; m < 8; m++) {
        SciQR_Matrix qr;
        SciQR_Options opts = {.ec_level = SCIQR_ECC_QUARTILE, .min_version = 1, .max_version = 40, .mask = m, .mode = SCIQR_MODE_AUTO};
        if (sciqr_encode((const uint8_t *)mask_payload, strlen(mask_payload), &opts, &qr, NULL) != SCIQR_OK) return 6;
        SciQR_PngOptions png = {.scale = 8, .border = 4, .fg_r = 0, .fg_g = 0, .fg_b = 0, .bg_r = 255, .bg_g = 255, .bg_b = 255};
        snprintf(path, sizeof(path), "%s/mask_%d.png", out_dir, m);
        if (sciqr_write_png_file(&qr, path, &png) != SCIQR_OK) return 7;
        fprintf(manifest, "MASK-%d\\t%s\\t%s\\n", m, path, mask_payload);
    }

    /* 4. Custom RGB color PNG */
    {
        SciQR_Matrix qr;
        const char *rgb_payload = "https://example.org/sciqr-rgb-color";
        SciQR_Options opts = {.ec_level = SCIQR_ECC_MEDIUM, .min_version = 1, .max_version = 40, .mask = -1, .mode = SCIQR_MODE_AUTO};
        if (sciqr_encode((const uint8_t *)rgb_payload, strlen(rgb_payload), &opts, &qr, NULL) != SCIQR_OK) return 8;
        SciQR_PngOptions png = {.scale = 8, .border = 4, .fg_r = 15, .fg_g = 98, .fg_b = 254, .bg_r = 255, .bg_g = 255, .bg_b = 255};
        snprintf(path, sizeof(path), "%s/rgb_color.png", out_dir);
        if (sciqr_write_png_file(&qr, path, &png) != SCIQR_OK) return 9;
        fprintf(manifest, "RGB-COLOR\\t%s\\t%s\\n", path, rgb_payload);
    }

    fclose(manifest);
    return 0;
}
"""
try cSource.write(to: genSrc, atomically: true, encoding: .utf8)

let manifestURL = tmpDir.appendingPathComponent("manifest.tsv")
let incDir = appDir.appendingPathComponent("c/include").path
let buildDir = appDir.appendingPathComponent("build").path

let compile = Process()
compile.executableURL = URL(fileURLWithPath: "/usr/bin/cc")
compile.arguments = [
    "-std=c17", "-O2", "-I", incDir,
    genSrc.path,
    "-L", buildDir, "-lsciqr",
    "-Wl,-rpath,\(buildDir)",
    "-lm", "-o", genBin.path
]
try compile.run()
compile.waitUntilExit()
guard compile.terminationStatus == 0 else {
    fputs("Error: Failed to compile oracle generator.\n", stderr)
    exit(1)
}

let runGen = Process()
runGen.executableURL = genBin
runGen.arguments = [tmpDir.path, manifestURL.path]
try runGen.run()
runGen.waitUntilExit()
guard runGen.terminationStatus == 0 else {
    fputs("Error: Oracle generator exited with status \(runGen.terminationStatus).\n", stderr)
    exit(1)
}

let manifest = try String(contentsOf: manifestURL, encoding: .utf8)
var total = 0
var passed = 0
var failures: [String] = []

for line in manifest.split(separator: "\n") {
    let parts = line.split(separator: "\t", maxSplits: 2, omittingEmptySubsequences: false)
    guard parts.count == 3 else { continue }
    let label = String(parts[0])
    let pngPath = String(parts[1])
    let expected = String(parts[2])
    total += 1

    let decoded = decodeQR(pngURL: URL(fileURLWithPath: pngPath))
    if decoded == expected {
        passed += 1
    } else {
        let gotDesc = decoded.map { "len=\($0.count) prefix='\(String($0.prefix(24)))'" } ?? "<nil>"
        failures.append("FAIL \(label): expected len=\(expected.count), got \(gotDesc)")
    }
}

print("CoreImage oracle decoded \(passed)/\(total) QR PNGs exactly.")
if !failures.isEmpty {
    for f in failures.prefix(25) {
        fputs(f + "\n", stderr)
    }
    if failures.count > 25 {
        fputs("... and \(failures.count - 25) more failures\n", stderr)
    }
    exit(1)
}
