#include "sciqr.h"

#include <stdlib.h>
#include <string.h>

typedef struct ByteBuf {
    uint8_t *data;
    size_t len;
    size_t cap;
    int err;
} ByteBuf;

static int bb_reserve(ByteBuf *b, size_t extra) {
    if (b->err) {
        return -1;
    }
    if (extra > SIZE_MAX - b->len) {
        b->err = 1;
        return -1;
    }
    size_t need = b->len + extra;
    if (need <= b->cap) {
        return 0;
    }
    size_t new_cap = b->cap == 0 ? 4096 : b->cap;
    while (new_cap < need) {
        if (new_cap > SIZE_MAX / 2) {
            new_cap = need;
            break;
        }
        new_cap *= 2;
    }
    uint8_t *p = (uint8_t *)realloc(b->data, new_cap);
    if (p == NULL) {
        b->err = 1;
        return -1;
    }
    b->data = p;
    b->cap = new_cap;
    return 0;
}

static void bb_append(ByteBuf *b, const uint8_t *src, size_t n) {
    if (n == 0 || bb_reserve(b, n) != 0) {
        return;
    }
    memcpy(b->data + b->len, src, n);
    b->len += n;
}

static void bb_append_u8(ByteBuf *b, uint8_t v) {
    if (bb_reserve(b, 1) != 0) {
        return;
    }
    b->data[b->len++] = v;
}

static void bb_append_be32(ByteBuf *b, uint32_t v) {
    uint8_t tmp[4] = {
        (uint8_t)(v >> 24),
        (uint8_t)(v >> 16),
        (uint8_t)(v >> 8),
        (uint8_t)(v),
    };
    bb_append(b, tmp, 4);
}

static void bb_append_le16(ByteBuf *b, uint16_t v) {
    uint8_t tmp[2] = {
        (uint8_t)(v & 0xFFu),
        (uint8_t)(v >> 8),
    };
    bb_append(b, tmp, 2);
}

/* IEEE 802.3 CRC-32 */
static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len) {
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (int j = 0; j < 8; j++) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

/* RFC 1950 Adler-32 */
static uint32_t adler32_compute(const uint8_t *data, size_t len) {
    const uint32_t MOD = 65521u;
    uint32_t s1 = 1u;
    uint32_t s2 = 0u;
    for (size_t i = 0; i < len; i++) {
        s1 = (s1 + data[i]) % MOD;
        s2 = (s2 + s1) % MOD;
    }
    return (s2 << 16) | s1;
}

static void png_write_chunk(ByteBuf *out, const char type[4],
                            const uint8_t *payload, size_t payload_len) {
    bb_append_be32(out, (uint32_t)payload_len);
    bb_append(out, (const uint8_t *)type, 4);
    if (payload_len > 0) {
        bb_append(out, payload, payload_len);
    }
    uint32_t crc = crc32_update(0u, (const uint8_t *)type, 4);
    if (payload_len > 0) {
        crc = crc32_update(crc, payload, payload_len);
    }
    bb_append_be32(out, crc);
}

static int build_zlib_stored(const uint8_t *raw, size_t raw_len, ByteBuf *out) {
    /* Zlib header: CM=8 (deflate), CINFO=7 (32K window), FLEVEL=0, FCHECK=1 -> 0x78 0x01 */
    const uint8_t hdr[2] = {0x78u, 0x01u};
    bb_append(out, hdr, 2);

    size_t offset = 0;
    do {
        size_t chunk = raw_len - offset;
        if (chunk > 65535u) {
            chunk = 65535u;
        }
        int is_last = (offset + chunk == raw_len) ? 1 : 0;
        bb_append_u8(out, is_last ? 0x01u : 0x00u);
        uint16_t len16 = (uint16_t)chunk;
        uint16_t nlen16 = (uint16_t)(~len16);
        bb_append_le16(out, len16);
        bb_append_le16(out, nlen16);
        if (chunk > 0) {
            bb_append(out, raw + offset, chunk);
        }
        offset += chunk;
    } while (offset < raw_len);

    uint32_t adler = adler32_compute(raw, raw_len);
    bb_append_be32(out, adler);
    return out->err ? SCIQR_ERR_ALLOC : SCIQR_OK;
}

int sciqr_encode_png_buffer(const SciQR_Matrix *qr, const SciQR_PngOptions *opts,
                            uint8_t **out_buf, size_t *out_len) {
    if (qr == NULL || out_buf == NULL || out_len == NULL ||
        qr->size <= 0 || qr->size > SCIQR_MAX_SIZE) {
        return SCIQR_ERR_INVALID_ARG;
    }

    SciQR_PngOptions cfg = {
        .scale = 10,
        .border = 4,
        .fg_r = 0, .fg_g = 0, .fg_b = 0,
        .bg_r = 255, .bg_g = 255, .bg_b = 255,
    };
    if (opts != NULL) {
        cfg = *opts;
    }
    if (cfg.scale < 1 || cfg.border < 0) {
        return SCIQR_ERR_INVALID_ARG;
    }

    int total_modules = qr->size + cfg.border * 2;
    if (total_modules > 0 && cfg.scale > 16384 / total_modules) {
        return SCIQR_ERR_INVALID_ARG;
    }
    size_t img_w = (size_t)(total_modules * cfg.scale);
    size_t img_h = img_w;

    int is_bw_gray = (cfg.fg_r == 0 && cfg.fg_g == 0 && cfg.fg_b == 0 &&
                      cfg.bg_r == 255 && cfg.bg_g == 255 && cfg.bg_b == 255);

    uint8_t bit_depth = is_bw_gray ? 1u : 8u;
    uint8_t color_type = is_bw_gray ? 0u : 2u;
    size_t row_data_bytes = is_bw_gray ? ((img_w + 7u) / 8u) : (img_w * 3u);
    size_t stride = 1u + row_data_bytes; /* leading filter byte 0x00 */

    if (img_h > SIZE_MAX / stride) {
        return SCIQR_ERR_ALLOC;
    }
    size_t raw_size = img_h * stride;
    uint8_t *raw = (uint8_t *)calloc(1u, raw_size);
    if (raw == NULL) {
        return SCIQR_ERR_ALLOC;
    }

    /* Render one template scanline per module row, then replicate `scale` times. */
    uint8_t *row_buf = (uint8_t *)calloc(1u, stride);
    if (row_buf == NULL) {
        free(raw);
        return SCIQR_ERR_ALLOC;
    }

    for (int my = -cfg.border; my < qr->size + cfg.border; my++) {
        memset(row_buf, 0, stride);
        row_buf[0] = 0x00u; /* Filter type: None */

        if (is_bw_gray) {
            /* 1-bit grayscale: 1 = white (bg), 0 = black (fg) */
            for (size_t px = 0; px < img_w; px++) {
                int mx = (int)(px / (size_t)cfg.scale) - cfg.border;
                int dark = sciqr_get_module(qr, mx, my);
                if (!dark) {
                    row_buf[1u + (px >> 3)] |= (uint8_t)(0x80u >> (px & 7u));
                }
            }
        } else {
            for (size_t px = 0; px < img_w; px++) {
                int mx = (int)(px / (size_t)cfg.scale) - cfg.border;
                int dark = sciqr_get_module(qr, mx, my);
                size_t p = 1u + px * 3u;
                row_buf[p]     = dark ? cfg.fg_r : cfg.bg_r;
                row_buf[p + 1] = dark ? cfg.fg_g : cfg.bg_g;
                row_buf[p + 2] = dark ? cfg.fg_b : cfg.bg_b;
            }
        }

        size_t base_y = (size_t)(my + cfg.border) * (size_t)cfg.scale;
        for (int sy = 0; sy < cfg.scale; sy++) {
            memcpy(raw + (base_y + (size_t)sy) * stride, row_buf, stride);
        }
    }
    free(row_buf);

    ByteBuf zbuf = {0};
    int rc = build_zlib_stored(raw, raw_size, &zbuf);
    free(raw);
    if (rc != SCIQR_OK) {
        free(zbuf.data);
        return rc;
    }

    ByteBuf png = {0};
    static const uint8_t PNG_SIG[8] = {137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
    bb_append(&png, PNG_SIG, 8);

    uint8_t ihdr[13];
    ihdr[0] = (uint8_t)((img_w >> 24) & 0xFFu);
    ihdr[1] = (uint8_t)((img_w >> 16) & 0xFFu);
    ihdr[2] = (uint8_t)((img_w >> 8) & 0xFFu);
    ihdr[3] = (uint8_t)(img_w & 0xFFu);
    ihdr[4] = (uint8_t)((img_h >> 24) & 0xFFu);
    ihdr[5] = (uint8_t)((img_h >> 16) & 0xFFu);
    ihdr[6] = (uint8_t)((img_h >> 8) & 0xFFu);
    ihdr[7] = (uint8_t)(img_h & 0xFFu);
    ihdr[8] = bit_depth;
    ihdr[9] = color_type;
    ihdr[10] = 0u; /* compression method: deflate */
    ihdr[11] = 0u; /* filter method: adaptive */
    ihdr[12] = 0u; /* interlace: none */
    png_write_chunk(&png, "IHDR", ihdr, sizeof(ihdr));

    static const uint8_t TEXT_SOFTWARE[] = "Software\0SciQR C17";
    png_write_chunk(&png, "tEXt", TEXT_SOFTWARE, sizeof(TEXT_SOFTWARE) - 1u);

    png_write_chunk(&png, "IDAT", zbuf.data, zbuf.len);
    free(zbuf.data);

    png_write_chunk(&png, "IEND", NULL, 0);

    if (png.err) {
        free(png.data);
        return SCIQR_ERR_ALLOC;
    }

    *out_buf = png.data;
    *out_len = png.len;
    return SCIQR_OK;
}

int sciqr_write_png_file(const SciQR_Matrix *qr, const char *path,
                         const SciQR_PngOptions *opts) {
    if (path == NULL || path[0] == '\0') {
        return SCIQR_ERR_INVALID_ARG;
    }
    uint8_t *buf = NULL;
    size_t len = 0;
    int rc = sciqr_encode_png_buffer(qr, opts, &buf, &len);
    if (rc != SCIQR_OK) {
        return rc;
    }
    FILE *fp = fopen(path, "wb");
    if (fp == NULL) {
        free(buf);
        return SCIQR_ERR_IO;
    }
    size_t written = fwrite(buf, 1u, len, fp);
    int close_rc = fclose(fp);
    free(buf);
    if (written != len || close_rc != 0) {
        return SCIQR_ERR_IO;
    }
    return SCIQR_OK;
}

void sciqr_free(void *ptr) {
    free(ptr);
}
