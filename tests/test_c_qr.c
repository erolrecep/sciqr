#include "sciqr.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            exit(1);                                                         \
        }                                                                    \
    } while (0)

static void test_sha256_vectors(void) {
    char hex[65];
    sciqr_sha256_hex((const uint8_t *)"", 0, hex);
    CHECK(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);

    sciqr_sha256_hex((const uint8_t *)"abc", 3, hex);
    CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);

    const char *msg = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    sciqr_sha256_hex((const uint8_t *)msg, strlen(msg), hex);
    CHECK(strcmp(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1") == 0);
}

static void test_tables_and_capacities(void) {
    /* ISO/IEC 18004 byte-mode max capacities */
    CHECK(sciqr_max_byte_capacity(1, SCIQR_ECC_LOW) == 17);
    CHECK(sciqr_max_byte_capacity(1, SCIQR_ECC_MEDIUM) == 14);
    CHECK(sciqr_max_byte_capacity(1, SCIQR_ECC_QUARTILE) == 11);
    CHECK(sciqr_max_byte_capacity(1, SCIQR_ECC_HIGH) == 7);

    CHECK(sciqr_max_byte_capacity(10, SCIQR_ECC_LOW) == 271);
    CHECK(sciqr_max_byte_capacity(40, SCIQR_ECC_LOW) == 2953);
    CHECK(sciqr_max_byte_capacity(40, SCIQR_ECC_MEDIUM) == 2331);
    CHECK(sciqr_max_byte_capacity(40, SCIQR_ECC_QUARTILE) == 1663);
    CHECK(sciqr_max_byte_capacity(40, SCIQR_ECC_HIGH) == 1273);

    /* Version 32 special alignment pattern step = 26 */
    int pos[7] = {0};
    int k = sciqr_alignment_positions(32, pos);
    CHECK(k == 6);
    CHECK(pos[0] == 6 && pos[1] == 34 && pos[2] == 60 &&
          pos[3] == 86 && pos[4] == 112 && pos[5] == 138);

    /* Version 1 has no alignment patterns */
    CHECK(sciqr_alignment_positions(1, pos) == 0);
}

static void test_modes_and_masks(void) {
    SciQR_Matrix qr;
    SciQR_Report rep;

    /* Numeric */
    const char *num = "01234567890123456789";
    CHECK(sciqr_encode((const uint8_t *)num, strlen(num), NULL, &qr, &rep) == SCIQR_OK);
    CHECK(rep.mode == SCIQR_MODE_NUMERIC);
    CHECK(rep.version == 1);

    /* Alphanumeric */
    const char *alpha = "HELLO WORLD 2026:A/B";
    CHECK(sciqr_encode((const uint8_t *)alpha, strlen(alpha), NULL, &qr, &rep) == SCIQR_OK);
    CHECK(rep.mode == SCIQR_MODE_ALPHANUMERIC);

    /* Byte (UTF-8) */
    const char *utf8 = "https://example.org/lab?alpha=0.05&mu=μm";
    CHECK(sciqr_encode((const uint8_t *)utf8, strlen(utf8), NULL, &qr, &rep) == SCIQR_OK);
    CHECK(rep.mode == SCIQR_MODE_BYTE);
    CHECK(rep.encode_time_us >= 0.0);

    /* Verify finder pattern corners */
    CHECK(sciqr_get_module(&qr, 0, 0) == 1);
    CHECK(sciqr_get_module(&qr, 6, 0) == 1);
    CHECK(sciqr_get_module(&qr, 1, 1) == 0);
    CHECK(sciqr_get_module(&qr, 3, 3) == 1);
    CHECK(sciqr_get_module(&qr, 8, qr.size - 8) == 1); /* dark module */

    /* Forced mask override 0..7 */
    for (int m = 0; m < 8; m++) {
        SciQR_Options opts = {
            .ec_level = SCIQR_ECC_MEDIUM,
            .min_version = 1,
            .max_version = 40,
            .mask = m,
            .mode = SCIQR_MODE_AUTO,
        };
        CHECK(sciqr_encode((const uint8_t *)utf8, strlen(utf8), &opts, &qr, &rep) == SCIQR_OK);
        CHECK(rep.mask == m);
        CHECK(rep.mask_penalties[m] > 0);
    }

    /* Auto-selected mask must match minimum penalty */
    int min_p = rep.mask_penalties[0];
    for (int m = 1; m < 8; m++) {
        if (rep.mask_penalties[m] < min_p) {
            min_p = rep.mask_penalties[m];
        }
    }
    CHECK(sciqr_encode((const uint8_t *)utf8, strlen(utf8), NULL, &qr, &rep) == SCIQR_OK);
    CHECK(rep.mask_penalties[rep.mask] == min_p);
}

static void test_all_versions_and_ec(void) {
    uint8_t payload[2953];
    for (size_t i = 0; i < sizeof(payload); i++) {
        payload[i] = (uint8_t)('a' + (i % 26));
    }

    for (int ec = 0; ec < 4; ec++) {
        for (int v = 1; v <= 40; v++) {
            int cap = sciqr_max_byte_capacity(v, ec);
            CHECK(cap > 0);
            SciQR_Options opts = {
                .ec_level = ec,
                .min_version = v,
                .max_version = v,
                .mask = -1,
                .mode = SCIQR_MODE_BYTE,
            };
            SciQR_Matrix qr;
            SciQR_Report rep;
            CHECK(sciqr_encode(payload, (size_t)cap, &opts, &qr, &rep) == SCIQR_OK);
            CHECK(rep.version == v);
            CHECK(rep.size == 17 + 4 * v);
            CHECK(rep.total_codewords == sciqr_raw_modules(v) / 8);

            /* Overflow by 1 byte must return SCIQR_ERR_DATA_TOO_LONG */
            CHECK(sciqr_encode(payload, (size_t)cap + 1u, &opts, &qr, &rep) == SCIQR_ERR_DATA_TOO_LONG);
        }
    }
}

static void test_png_writer(void) {
    const char *text = "https://doi.org/10.1038/s41586-020-2649-2";
    SciQR_Matrix qr;
    CHECK(sciqr_encode((const uint8_t *)text, strlen(text), NULL, &qr, NULL) == SCIQR_OK);

    /* 1-bit grayscale B/W */
    uint8_t *buf = NULL;
    size_t len = 0;
    SciQR_PngOptions bw = {
        .scale = 8, .border = 4,
        .fg_r = 0, .fg_g = 0, .fg_b = 0,
        .bg_r = 255, .bg_g = 255, .bg_b = 255,
    };
    CHECK(sciqr_encode_png_buffer(&qr, &bw, &buf, &len) == SCIQR_OK);
    CHECK(len > 33 && memcmp(buf, "\x89PNG\r\n\x1a\n", 8) == 0);
    CHECK(buf[24] == 1 && buf[25] == 0); /* 1-bit grayscale */
    sciqr_free(buf);

    /* 24-bit RGB custom colors */
    SciQR_PngOptions rgb = {
        .scale = 6, .border = 2,
        .fg_r = 15, .fg_g = 98, .fg_b = 254,
        .bg_r = 248, .bg_g = 250, .bg_b = 252,
    };
    CHECK(sciqr_encode_png_buffer(&qr, &rgb, &buf, &len) == SCIQR_OK);
    CHECK(len > 33 && memcmp(buf, "\x89PNG\r\n\x1a\n", 8) == 0);
    CHECK(buf[24] == 8 && buf[25] == 2); /* 8-bit RGB */
    sciqr_free(buf);
}

static void test_error_handling(void) {
    SciQR_Matrix qr;
    CHECK(sciqr_encode(NULL, 5, NULL, &qr, NULL) == SCIQR_ERR_INVALID_ARG);
    CHECK(sciqr_encode((const uint8_t *)"ok", 2, NULL, NULL, NULL) == SCIQR_ERR_INVALID_ARG);

    SciQR_Options bad_ec = {.ec_level = 9, .min_version = 1, .max_version = 40, .mask = -1, .mode = 0};
    CHECK(sciqr_encode((const uint8_t *)"ok", 2, &bad_ec, &qr, NULL) == SCIQR_ERR_INVALID_ARG);

    SciQR_Options bad_mask = {.ec_level = 1, .min_version = 1, .max_version = 40, .mask = 8, .mode = 0};
    CHECK(sciqr_encode((const uint8_t *)"ok", 2, &bad_mask, &qr, NULL) == SCIQR_ERR_INVALID_ARG);

    /* Empty string is valid in QR Code */
    CHECK(sciqr_encode((const uint8_t *)"", 0, NULL, &qr, NULL) == SCIQR_OK);
}

int main(void) {
    test_sha256_vectors();
    test_tables_and_capacities();
    test_modes_and_masks();
    test_all_versions_and_ec();
    test_png_writer();
    test_error_handling();
    printf("All C17 SciQR unit tests passed (%d checks).\n", g_checks);
    return 0;
}
