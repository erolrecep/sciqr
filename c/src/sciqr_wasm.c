#include "sciqr.h"

#include <stdio.h>
#include <stdlib.h>

static uint8_t *g_png_buf = NULL;
static size_t g_png_len = 0;
static char g_sha_hex[65];
static char g_report_json[1024];

void *sciqr_wasm_alloc(size_t n) {
    return malloc(n > 0 ? n : 1u);
}

void sciqr_wasm_free(void *ptr) {
    free(ptr);
}

int sciqr_wasm_max_capacity(int ec_level) {
    return sciqr_max_byte_capacity(SCIQR_MAX_VERSION, ec_level);
}

const char *sciqr_wasm_sha256_hex(const uint8_t *data, size_t len) {
    sciqr_sha256_hex(data, len, g_sha_hex);
    return g_sha_hex;
}

int sciqr_wasm_encode(const uint8_t *data, size_t len,
                      int ec_level, int mask, int scale, int border,
                      uint32_t fg_rgb, uint32_t bg_rgb) {
    if (g_png_buf != NULL) {
        sciqr_free(g_png_buf);
        g_png_buf = NULL;
        g_png_len = 0;
    }
    g_report_json[0] = '\0';

    SciQR_Options opts = {
        .ec_level = ec_level,
        .min_version = 1,
        .max_version = SCIQR_MAX_VERSION,
        .mask = mask,
        .mode = SCIQR_MODE_AUTO,
    };

    SciQR_Matrix qr;
    SciQR_Report rep;
    int rc = sciqr_encode(data, len, &opts, &qr, &rep);
    if (rc != SCIQR_OK) {
        return rc;
    }

    SciQR_PngOptions png_opts = {
        .scale = scale,
        .border = border,
        .fg_r = (uint8_t)((fg_rgb >> 16) & 0xFFu),
        .fg_g = (uint8_t)((fg_rgb >> 8) & 0xFFu),
        .fg_b = (uint8_t)(fg_rgb & 0xFFu),
        .bg_r = (uint8_t)((bg_rgb >> 16) & 0xFFu),
        .bg_g = (uint8_t)((bg_rgb >> 8) & 0xFFu),
        .bg_b = (uint8_t)(bg_rgb & 0xFFu),
    };

    rc = sciqr_encode_png_buffer(&qr, &png_opts, &g_png_buf, &g_png_len);
    if (rc != SCIQR_OK) {
        g_png_buf = NULL;
        g_png_len = 0;
        return rc;
    }

    sciqr_sha256_hex(data, len, g_sha_hex);

    snprintf(g_report_json, sizeof(g_report_json),
        "{\"version\":%d,\"size\":%d,\"ec_level\":\"%s\",\"mode\":\"%s\","
        "\"mask\":%d,\"mask_penalties\":[%d,%d,%d,%d,%d,%d,%d,%d],"
        "\"data_bytes\":%d,\"data_codewords\":%d,\"ec_codewords\":%d,"
        "\"total_codewords\":%d,\"num_blocks\":%d,\"capacity_bytes\":%d,"
        "\"dark_modules\":%d,\"total_modules\":%d,\"dark_ratio\":%.6f,"
        "\"encode_time_us\":%.2f,\"sha256\":\"%s\"}",
        rep.version, rep.size, sciqr_ec_name(rep.ec_level), sciqr_mode_name(rep.mode),
        rep.mask,
        rep.mask_penalties[0], rep.mask_penalties[1], rep.mask_penalties[2], rep.mask_penalties[3],
        rep.mask_penalties[4], rep.mask_penalties[5], rep.mask_penalties[6], rep.mask_penalties[7],
        rep.data_bytes, rep.data_codewords, rep.ec_codewords,
        rep.total_codewords, rep.num_blocks, rep.capacity_bytes,
        rep.dark_modules, rep.total_modules, rep.dark_ratio,
        rep.encode_time_us, g_sha_hex);

    return SCIQR_OK;
}

const uint8_t *sciqr_wasm_png_ptr(void) {
    return g_png_buf;
}

size_t sciqr_wasm_png_len(void) {
    return g_png_len;
}

const char *sciqr_wasm_report_json(void) {
    return g_report_json;
}

const char *sciqr_wasm_version(void) {
    return sciqr_version_str();
}
