#ifndef SCIQR_H
#define SCIQR_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SCIQR_MAX_VERSION 40
#define SCIQR_MAX_SIZE 177
#define SCIQR_MAX_MODULES (SCIQR_MAX_SIZE * SCIQR_MAX_SIZE)

#define SCIQR_VERSION_STR "1.0.0"

typedef enum SciQR_Ecc {
    SCIQR_ECC_LOW      = 0, /* ~7% recovery  */
    SCIQR_ECC_MEDIUM   = 1, /* ~15% recovery */
    SCIQR_ECC_QUARTILE = 2, /* ~25% recovery */
    SCIQR_ECC_HIGH     = 3  /* ~30% recovery */
} SciQR_Ecc;

typedef enum SciQR_Mode {
    SCIQR_MODE_AUTO         = 0,
    SCIQR_MODE_NUMERIC      = 1,
    SCIQR_MODE_ALPHANUMERIC = 2,
    SCIQR_MODE_BYTE         = 3
} SciQR_Mode;

typedef enum SciQR_Status {
    SCIQR_OK                = 0,
    SCIQR_ERR_INVALID_ARG   = -1,
    SCIQR_ERR_DATA_TOO_LONG = -2,
    SCIQR_ERR_IO            = -3,
    SCIQR_ERR_ALLOC         = -4
} SciQR_Status;

typedef struct SciQR_Options {
    int ec_level;    /* SCIQR_ECC_* (default SCIQR_ECC_MEDIUM) */
    int min_version; /* 1..40 (default 1)                      */
    int max_version; /* 1..40 (default 40)                     */
    int mask;        /* -1 for auto-optimal, or 0..7 override  */
    int mode;        /* SCIQR_MODE_AUTO or explicit mode       */
} SciQR_Options;

typedef struct SciQR_Report {
    int version;
    int size;
    int ec_level;
    int mode;
    int mask;
    int mask_penalties[8];
    int data_bytes;
    int data_codewords;
    int ec_codewords;
    int total_codewords;
    int num_blocks;
    int capacity_bytes;
    int dark_modules;
    int total_modules;
    double dark_ratio;
    double encode_time_us;
} SciQR_Report;

typedef struct SciQR_Matrix {
    int version;
    int size;
    uint8_t modules[SCIQR_MAX_MODULES]; /* 0 = light, 1 = dark, row-major y * size + x */
} SciQR_Matrix;

typedef struct SciQR_PngOptions {
    int scale;     /* pixels per module (default 10, >= 1) */
    int border;    /* quiet zone in modules (default 4, >= 0) */
    uint8_t fg_r;
    uint8_t fg_g;
    uint8_t fg_b;
    uint8_t bg_r;
    uint8_t bg_g;
    uint8_t bg_b;
} SciQR_PngOptions;

/* Core encoding and inspection */
int sciqr_encode(const uint8_t *data, size_t len, const SciQR_Options *opts,
                 SciQR_Matrix *out_qr, SciQR_Report *out_report);
int sciqr_get_module(const SciQR_Matrix *qr, int x, int y);
int sciqr_max_byte_capacity(int version, int ec_level);

/* Internal table helpers exposed for diagnostics and unit tests */
int sciqr_raw_modules(int version);
int sciqr_data_codewords(int version, int ec_level);
int sciqr_alignment_positions(int version, int out_pos[7]);
int sciqr_ecc_codewords_per_block(int version, int ec_level);
int sciqr_num_ec_blocks(int version, int ec_level);

/* PNG output (zero external dependencies) */
int sciqr_encode_png_buffer(const SciQR_Matrix *qr, const SciQR_PngOptions *opts,
                            uint8_t **out_buf, size_t *out_len);
int sciqr_write_png_file(const SciQR_Matrix *qr, const char *path,
                         const SciQR_PngOptions *opts);
void sciqr_free(void *ptr);

/* Terminal rendering */
void sciqr_print_terminal(const SciQR_Matrix *qr, int border, FILE *stream);

/* SHA-256 provenance hashing (FIPS 180-4) */
void sciqr_sha256(const uint8_t *data, size_t len, uint8_t out_digest[32]);
void sciqr_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]);

/* Metadata strings */
const char *sciqr_status_str(int status);
const char *sciqr_version_str(void);
const char *sciqr_ec_name(int ec_level);
const char *sciqr_mode_name(int mode);

#ifdef __cplusplus
}
#endif

#endif /* SCIQR_H */
