#define _POSIX_C_SOURCE 200809L

#include "sciqr.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char ALPHANUM_CHARSET[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";

/* Bit buffer for QR codewords (max version 40 = 3706 bytes = 29648 bits). */
#define MAX_CODEWORDS 3706
#define MAX_DATA_BYTES 2956

typedef struct BitBuf {
    uint8_t data[MAX_CODEWORDS];
    size_t bit_len;
} BitBuf;

static void bitbuf_append(BitBuf *bb, uint32_t val, int num_bits) {
    for (int i = num_bits - 1; i >= 0; i--) {
        uint8_t bit = (uint8_t)((val >> i) & 1u);
        size_t byte_idx = bb->bit_len >> 3;
        int bit_pos = 7 - (int)(bb->bit_len & 7u);
        if (bit) {
            bb->data[byte_idx] |= (uint8_t)(1u << bit_pos);
        }
        bb->bit_len++;
    }
}

static int alphanum_index(uint8_t c) {
    const char *p = strchr(ALPHANUM_CHARSET, (int)c);
    if (p == NULL || c == '\0') {
        return -1;
    }
    return (int)(p - ALPHANUM_CHARSET);
}

static int is_all_numeric(const uint8_t *data, size_t len) {
    if (len == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        if (data[i] < '0' || data[i] > '9') {
            return 0;
        }
    }
    return 1;
}

static int is_all_alphanum(const uint8_t *data, size_t len) {
    if (len == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        if (alphanum_index(data[i]) < 0) {
            return 0;
        }
    }
    return 1;
}

static int char_count_bits(int mode, int version) {
    if (mode == SCIQR_MODE_NUMERIC) {
        return version <= 9 ? 10 : (version <= 26 ? 12 : 14);
    }
    if (mode == SCIQR_MODE_ALPHANUMERIC) {
        return version <= 9 ? 9 : (version <= 26 ? 11 : 13);
    }
    return version <= 9 ? 8 : 16; /* BYTE */
}

static size_t payload_bit_length(int mode, size_t len) {
    if (mode == SCIQR_MODE_NUMERIC) {
        size_t full = len / 3;
        size_t rem = len % 3;
        return full * 10 + (rem == 2 ? 7 : (rem == 1 ? 4 : 0));
    }
    if (mode == SCIQR_MODE_ALPHANUMERIC) {
        return (len / 2) * 11 + (len % 2) * 6;
    }
    return len * 8;
}

static int mode_indicator(int mode) {
    if (mode == SCIQR_MODE_NUMERIC) {
        return 0x1;
    }
    if (mode == SCIQR_MODE_ALPHANUMERIC) {
        return 0x2;
    }
    return 0x4; /* BYTE */
}

static int ec_format_bits(int ec_level) {
    /* ISO/IEC 18004 Table 12: L=01(1), M=00(0), Q=11(3), H=10(2) */
    static const int MAP[4] = {1, 0, 3, 2};
    return MAP[ec_level & 3];
}

/* GF(2^8) multiplication modulo primitive polynomial x^8 + x^4 + x^3 + x^2 + 1 (0x11D). */
static uint8_t gf_mul(uint8_t x, uint8_t y) {
    int z = 0;
    for (int i = 7; i >= 0; i--) {
        z = (z << 1) ^ ((z >> 7) * 0x11D);
        z ^= ((y >> i) & 1) * x;
    }
    return (uint8_t)z;
}

static void rs_compute_divisor(int degree, uint8_t result[]) {
    memset(result, 0, (size_t)degree);
    result[degree - 1] = 1u;
    uint8_t root = 1u;
    for (int i = 0; i < degree; i++) {
        for (int j = 0; j < degree; j++) {
            result[j] = gf_mul(result[j], root);
            if (j + 1 < degree) {
                result[j] ^= result[j + 1];
            }
        }
        root = gf_mul(root, 0x02u);
    }
}

static void rs_compute_remainder(const uint8_t *data, int data_len,
                                 const uint8_t *gen, int degree,
                                 uint8_t result[]) {
    memset(result, 0, (size_t)degree);
    for (int i = 0; i < data_len; i++) {
        uint8_t factor = (uint8_t)(data[i] ^ result[0]);
        memmove(result, result + 1, (size_t)(degree - 1));
        result[degree - 1] = 0u;
        for (int j = 0; j < degree; j++) {
            result[j] ^= gf_mul(gen[j], factor);
        }
    }
}

static inline void set_func_module(SciQR_Matrix *qr, uint8_t *is_func,
                                   int x, int y, int dark) {
    if (x < 0 || x >= qr->size || y < 0 || y >= qr->size) {
        return;
    }
    int idx = y * qr->size + x;
    qr->modules[idx] = dark ? 1u : 0u;
    is_func[idx] = 1u;
}

static void draw_finder_pattern(SciQR_Matrix *qr, uint8_t *is_func, int cx, int cy) {
    for (int dy = -4; dy <= 4; dy++) {
        for (int dx = -4; dx <= 4; dx++) {
            int adx = dx < 0 ? -dx : dx;
            int ady = dy < 0 ? -dy : dy;
            int dist = adx > ady ? adx : ady;
            int x = cx + dx;
            int y = cy + dy;
            if (x >= 0 && x < qr->size && y >= 0 && y < qr->size) {
                int dark = (dist != 2 && dist != 4) ? 1 : 0;
                set_func_module(qr, is_func, x, y, dark);
            }
        }
    }
}

static void draw_alignment_pattern(SciQR_Matrix *qr, uint8_t *is_func, int cx, int cy) {
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            int adx = dx < 0 ? -dx : dx;
            int ady = dy < 0 ? -dy : dy;
            int dist = adx > ady ? adx : ady;
            set_func_module(qr, is_func, cx + dx, cy + dy, dist != 1 ? 1 : 0);
        }
    }
}

static void draw_format_bits(SciQR_Matrix *qr, uint8_t *is_func, int ec_level, int mask) {
    int data = (ec_format_bits(ec_level) << 3) | mask;
    int rem = data;
    for (int i = 0; i < 10; i++) {
        rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    }
    int bits = ((data << 10) | rem) ^ 0x5412;

    /* First copy: around top-left finder pattern */
    for (int i = 0; i <= 5; i++) {
        set_func_module(qr, is_func, 8, i, (bits >> i) & 1);
    }
    set_func_module(qr, is_func, 8, 7, (bits >> 6) & 1);
    set_func_module(qr, is_func, 8, 8, (bits >> 7) & 1);
    set_func_module(qr, is_func, 7, 8, (bits >> 8) & 1);
    for (int i = 9; i < 15; i++) {
        set_func_module(qr, is_func, 14 - i, 8, (bits >> i) & 1);
    }

    /* Second copy: bottom-left vertical & top-right horizontal */
    for (int i = 0; i < 8; i++) {
        set_func_module(qr, is_func, qr->size - 1 - i, 8, (bits >> i) & 1);
    }
    for (int i = 8; i < 15; i++) {
        set_func_module(qr, is_func, 8, qr->size - 15 + i, (bits >> i) & 1);
    }
    set_func_module(qr, is_func, 8, qr->size - 8, 1); /* Always dark module */
}

static void draw_function_patterns(SciQR_Matrix *qr, uint8_t *is_func, int version) {
    int size = qr->size;

    /* Timing patterns */
    for (int i = 0; i < size; i++) {
        set_func_module(qr, is_func, 6, i, (i % 2) == 0);
        set_func_module(qr, is_func, i, 6, (i % 2) == 0);
    }

    /* Three finder patterns (overwrite timing intersections) */
    draw_finder_pattern(qr, is_func, 3, 3);
    draw_finder_pattern(qr, is_func, size - 4, 3);
    draw_finder_pattern(qr, is_func, 3, size - 4);

    /* Alignment patterns */
    int align_pos[7];
    int num_align = sciqr_alignment_positions(version, align_pos);
    for (int i = 0; i < num_align; i++) {
        for (int j = 0; j < num_align; j++) {
            if ((i == 0 && j == 0) ||
                (i == 0 && j == num_align - 1) ||
                (i == num_align - 1 && j == 0)) {
                continue;
            }
            draw_alignment_pattern(qr, is_func, align_pos[i], align_pos[j]);
        }
    }

    /* Reserve format info modules with dummy values (redrawn per mask). */
    draw_format_bits(qr, is_func, 0, 0);

    /* Version information BCH(18,6) mod 0x1F25 for versions 7..40 */
    if (version >= 7) {
        int rem = version;
        for (int i = 0; i < 12; i++) {
            rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
        }
        int bits = (version << 12) | rem;
        for (int i = 0; i < 18; i++) {
            int bit = (bits >> i) & 1;
            int a = size - 11 + (i % 3);
            int b = i / 3;
            set_func_module(qr, is_func, a, b, bit);
            set_func_module(qr, is_func, b, a, bit);
        }
    }
}

static void draw_codewords(SciQR_Matrix *qr, const uint8_t *is_func,
                           const uint8_t *codewords, size_t cw_len) {
    int size = qr->size;
    size_t bit_idx = 0;
    size_t total_bits = cw_len * 8u;

    for (int right = size - 1; right >= 1; right -= 2) {
        if (right == 6) {
            right = 5;
        }
        for (int vert = 0; vert < size; vert++) {
            for (int j = 0; j < 2; j++) {
                int x = right - j;
                int upward = ((right + 1) & 2) == 0;
                int y = upward ? (size - 1 - vert) : vert;
                int idx = y * size + x;
                if (!is_func[idx] && bit_idx < total_bits) {
                    int bit = (codewords[bit_idx >> 3] >> (7 - (bit_idx & 7u))) & 1;
                    qr->modules[idx] = (uint8_t)bit;
                    bit_idx++;
                }
            }
        }
    }
}

static int mask_invert(int mask, int x, int y) {
    switch (mask) {
        case 0: return ((x + y) % 2) == 0;
        case 1: return (y % 2) == 0;
        case 2: return (x % 3) == 0;
        case 3: return ((x + y) % 3) == 0;
        case 4: return ((x / 3 + y / 2) % 2) == 0;
        case 5: return ((x * y) % 2 + (x * y) % 3) == 0;
        case 6: return (((x * y) % 2 + (x * y) % 3) % 2) == 0;
        case 7: return (((x + y) % 2 + (x * y) % 3) % 2) == 0;
        default: return 0;
    }
}

static void apply_mask(SciQR_Matrix *qr, const uint8_t *is_func, int mask) {
    int size = qr->size;
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            int idx = y * size + x;
            if (!is_func[idx] && mask_invert(mask, x, y)) {
                qr->modules[idx] ^= 1u;
            }
        }
    }
}

/* ISO/IEC 18004 Section 7.8.3.1 penalty evaluation helpers. */
static void finder_penalty_add_history(int run_len, int history[7], int size) {
    if (history[0] == 0) {
        run_len += size; /* Virtual light quiet zone */
    }
    memmove(&history[1], &history[0], 6 * sizeof(int));
    history[0] = run_len;
}

static int finder_penalty_count_patterns(const int history[7], int size) {
    int n = history[1];
    int core = (n > 0 && history[2] == n && history[3] == n * 3 &&
                history[4] == n && history[5] == n) ? 1 : 0;
    if (!core) {
        return 0;
    }
    int count = 0;
    /* Note: check against both leading and trailing light runs (4*n). */
    if (history[0] >= n * 4 && history[6] >= n) {
        count++;
    }
    (void)size;
    return count;
}

static int finder_penalty_terminate_and_count(int cur_color, int cur_len,
                                              int history[7], int size) {
    if (cur_color == 1) {
        finder_penalty_add_history(cur_len, history, size);
        cur_len = 0;
    }
    cur_len += size;
    finder_penalty_add_history(cur_len, history, size);
    return finder_penalty_count_patterns(history, size);
}

static int compute_penalty(const SciQR_Matrix *qr) {
    int size = qr->size;
    int penalty = 0;

    /* Rule 1 (runs >= 5) and Rule 3 (finder-like patterns) — rows */
    for (int y = 0; y < size; y++) {
        int run_color = 0;
        int run_x = 0;
        int run_history[7] = {0};
        for (int x = 0; x < size; x++) {
            int c = qr->modules[y * size + x];
            if (c == run_color) {
                run_x++;
                if (run_x == 5) {
                    penalty += 3;
                } else if (run_x > 5) {
                    penalty++;
                }
            } else {
                finder_penalty_add_history(run_x, run_history, size);
                if (run_color == 0) {
                    penalty += finder_penalty_count_patterns(run_history, size) * 40;
                }
                run_color = c;
                run_x = 1;
            }
        }
        penalty += finder_penalty_terminate_and_count(run_color, run_x, run_history, size) * 40;
    }

    /* Rule 1 and Rule 3 — columns */
    for (int x = 0; x < size; x++) {
        int run_color = 0;
        int run_y = 0;
        int run_history[7] = {0};
        for (int y = 0; y < size; y++) {
            int c = qr->modules[y * size + x];
            if (c == run_color) {
                run_y++;
                if (run_y == 5) {
                    penalty += 3;
                } else if (run_y > 5) {
                    penalty++;
                }
            } else {
                finder_penalty_add_history(run_y, run_history, size);
                if (run_color == 0) {
                    penalty += finder_penalty_count_patterns(run_history, size) * 40;
                }
                run_color = c;
                run_y = 1;
            }
        }
        penalty += finder_penalty_terminate_and_count(run_color, run_y, run_history, size) * 40;
    }

    /* Rule 2: 2x2 blocks of identical modules */
    for (int y = 0; y < size - 1; y++) {
        for (int x = 0; x < size - 1; x++) {
            uint8_t c = qr->modules[y * size + x];
            if (c == qr->modules[y * size + x + 1] &&
                c == qr->modules[(y + 1) * size + x] &&
                c == qr->modules[(y + 1) * size + x + 1]) {
                penalty += 3;
            }
        }
    }

    /* Rule 4: balance of dark vs light modules */
    int dark = 0;
    int total = size * size;
    for (int i = 0; i < total; i++) {
        dark += qr->modules[i];
    }
    int k = abs(dark * 20 - total * 10) / total;
    penalty += k * 10;

    return penalty;
}

static void add_ecc_and_interleave(const uint8_t *data, int data_cw,
                                   int version, int ec_level,
                                   uint8_t *out_cw, size_t *out_len) {
    int num_blocks = sciqr_num_ec_blocks(version, ec_level);
    int ec_per_block = sciqr_ecc_codewords_per_block(version, ec_level);
    int raw_cw = sciqr_raw_modules(version) / 8;
    int num_short = num_blocks - (raw_cw % num_blocks);
    int short_block_len = raw_cw / num_blocks;
    int short_data_len = short_block_len - ec_per_block;

    uint8_t rs_div[30];
    rs_compute_divisor(ec_per_block, rs_div);

    uint8_t ecc_blocks[81][30];
    int block_data_off[81];
    int block_data_len[81];

    int pos = 0;
    for (int b = 0; b < num_blocks; b++) {
        int dlen = short_data_len + (b < num_short ? 0 : 1);
        block_data_off[b] = pos;
        block_data_len[b] = dlen;
        rs_compute_remainder(data + pos, dlen, rs_div, ec_per_block, ecc_blocks[b]);
        pos += dlen;
    }

    (void)data_cw;
    size_t out_idx = 0;

    /* Interleave data codewords */
    int max_data_len = short_data_len + (num_short < num_blocks ? 1 : 0);
    for (int i = 0; i < max_data_len; i++) {
        for (int b = 0; b < num_blocks; b++) {
            if (i < block_data_len[b]) {
                out_cw[out_idx++] = data[block_data_off[b] + i];
            }
        }
    }

    /* Interleave error-correction codewords */
    for (int i = 0; i < ec_per_block; i++) {
        for (int b = 0; b < num_blocks; b++) {
            out_cw[out_idx++] = ecc_blocks[b][i];
        }
    }

    *out_len = out_idx;
}

static double now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec / 1e3;
}

int sciqr_encode(const uint8_t *data, size_t len, const SciQR_Options *opts,
                 SciQR_Matrix *out_qr, SciQR_Report *out_report) {
    if ((data == NULL && len > 0) || out_qr == NULL) {
        return SCIQR_ERR_INVALID_ARG;
    }

    double t0 = now_us();

    SciQR_Options cfg = {
        .ec_level = SCIQR_ECC_MEDIUM,
        .min_version = 1,
        .max_version = SCIQR_MAX_VERSION,
        .mask = -1,
        .mode = SCIQR_MODE_AUTO,
    };
    if (opts != NULL) {
        cfg = *opts;
    }

    if (cfg.ec_level < SCIQR_ECC_LOW || cfg.ec_level > SCIQR_ECC_HIGH) {
        return SCIQR_ERR_INVALID_ARG;
    }
    if (cfg.min_version < 1 || cfg.max_version > SCIQR_MAX_VERSION ||
        cfg.min_version > cfg.max_version) {
        return SCIQR_ERR_INVALID_ARG;
    }
    if (cfg.mask < -1 || cfg.mask > 7) {
        return SCIQR_ERR_INVALID_ARG;
    }

    int mode = cfg.mode;
    if (mode == SCIQR_MODE_AUTO) {
        if (is_all_numeric(data, len)) {
            mode = SCIQR_MODE_NUMERIC;
        } else if (is_all_alphanum(data, len)) {
            mode = SCIQR_MODE_ALPHANUMERIC;
        } else {
            mode = SCIQR_MODE_BYTE;
        }
    } else if (mode == SCIQR_MODE_NUMERIC) {
        if (!is_all_numeric(data, len)) {
            return SCIQR_ERR_INVALID_ARG;
        }
    } else if (mode == SCIQR_MODE_ALPHANUMERIC) {
        if (!is_all_alphanum(data, len)) {
            return SCIQR_ERR_INVALID_ARG;
        }
    } else if (mode != SCIQR_MODE_BYTE) {
        return SCIQR_ERR_INVALID_ARG;
    }

    size_t pbits = payload_bit_length(mode, len);
    int version = -1;
    int data_cw = 0;

    for (int v = cfg.min_version; v <= cfg.max_version; v++) {
        int cap_cw = sciqr_data_codewords(v, cfg.ec_level);
        size_t need_bits = 4u + (size_t)char_count_bits(mode, v) + pbits;
        if (need_bits <= (size_t)cap_cw * 8u) {
            version = v;
            data_cw = cap_cw;
            break;
        }
    }
    if (version < 0) {
        return SCIQR_ERR_DATA_TOO_LONG;
    }

    /* Pack bitstream */
    BitBuf bb;
    memset(&bb, 0, sizeof(bb));
    bitbuf_append(&bb, (uint32_t)mode_indicator(mode), 4);
    bitbuf_append(&bb, (uint32_t)len, char_count_bits(mode, version));

    if (mode == SCIQR_MODE_NUMERIC) {
        size_t i = 0;
        while (i + 3 <= len) {
            uint32_t val = (uint32_t)(data[i] - '0') * 100u +
                           (uint32_t)(data[i + 1] - '0') * 10u +
                           (uint32_t)(data[i + 2] - '0');
            bitbuf_append(&bb, val, 10);
            i += 3;
        }
        if (i + 2 == len) {
            uint32_t val = (uint32_t)(data[i] - '0') * 10u +
                           (uint32_t)(data[i + 1] - '0');
            bitbuf_append(&bb, val, 7);
        } else if (i + 1 == len) {
            bitbuf_append(&bb, (uint32_t)(data[i] - '0'), 4);
        }
    } else if (mode == SCIQR_MODE_ALPHANUMERIC) {
        size_t i = 0;
        while (i + 2 <= len) {
            uint32_t val = (uint32_t)alphanum_index(data[i]) * 45u +
                           (uint32_t)alphanum_index(data[i + 1]);
            bitbuf_append(&bb, val, 11);
            i += 2;
        }
        if (i + 1 == len) {
            bitbuf_append(&bb, (uint32_t)alphanum_index(data[i]), 6);
        }
    } else {
        for (size_t i = 0; i < len; i++) {
            bitbuf_append(&bb, data[i], 8);
        }
    }

    size_t cap_bits = (size_t)data_cw * 8u;
    size_t term_bits = cap_bits - bb.bit_len;
    if (term_bits > 4u) {
        term_bits = 4u;
    }
    bitbuf_append(&bb, 0u, (int)term_bits);

    size_t rem_bits = (8u - (bb.bit_len & 7u)) & 7u;
    if (rem_bits > 0u) {
        bitbuf_append(&bb, 0u, (int)rem_bits);
    }

    uint8_t pad_byte = 0xECu;
    while (bb.bit_len < cap_bits) {
        bitbuf_append(&bb, pad_byte, 8);
        pad_byte = (pad_byte == 0xECu) ? 0x11u : 0xECu;
    }

    /* Reed-Solomon ECC & interleaving */
    uint8_t all_cw[MAX_CODEWORDS];
    size_t all_cw_len = 0;
    add_ecc_and_interleave(bb.data, data_cw, version, cfg.ec_level, all_cw, &all_cw_len);

    /* Construct base matrix (function patterns + interleaved codewords) */
    memset(out_qr, 0, sizeof(*out_qr));
    out_qr->version = version;
    out_qr->size = 17 + 4 * version;

    uint8_t *is_func = (uint8_t *)calloc(1u, (size_t)(out_qr->size * out_qr->size));
    if (is_func == NULL) {
        return SCIQR_ERR_ALLOC;
    }

    draw_function_patterns(out_qr, is_func, version);
    draw_codewords(out_qr, is_func, all_cw, all_cw_len);

    /* Evaluate all 8 masks for diagnostics (and auto-selection when cfg.mask == -1) */
    int penalties[8];
    int best_mask = 0;
    int best_penalty = 0x7FFFFFFF;

    for (int m = 0; m < 8; m++) {
        apply_mask(out_qr, is_func, m);
        draw_format_bits(out_qr, is_func, cfg.ec_level, m);
        int p = compute_penalty(out_qr);
        penalties[m] = p;
        if (p < best_penalty) {
            best_penalty = p;
            best_mask = m;
        }
        apply_mask(out_qr, is_func, m); /* XOR back to base */
    }

    int chosen_mask = (cfg.mask >= 0) ? cfg.mask : best_mask;
    apply_mask(out_qr, is_func, chosen_mask);
    draw_format_bits(out_qr, is_func, cfg.ec_level, chosen_mask);
    free(is_func);

    double elapsed_us = now_us() - t0;

    if (out_report != NULL) {
        int total_mod = out_qr->size * out_qr->size;
        int dark_mod = 0;
        for (int i = 0; i < total_mod; i++) {
            dark_mod += out_qr->modules[i];
        }
        int num_blocks = sciqr_num_ec_blocks(version, cfg.ec_level);
        int ec_per_block = sciqr_ecc_codewords_per_block(version, cfg.ec_level);

        out_report->version = version;
        out_report->size = out_qr->size;
        out_report->ec_level = cfg.ec_level;
        out_report->mode = mode;
        out_report->mask = chosen_mask;
        memcpy(out_report->mask_penalties, penalties, sizeof(penalties));
        out_report->data_bytes = (int)len;
        out_report->data_codewords = data_cw;
        out_report->ec_codewords = num_blocks * ec_per_block;
        out_report->total_codewords = (int)all_cw_len;
        out_report->num_blocks = num_blocks;
        out_report->capacity_bytes = sciqr_max_byte_capacity(version, cfg.ec_level);
        out_report->dark_modules = dark_mod;
        out_report->total_modules = total_mod;
        out_report->dark_ratio = total_mod > 0 ? (double)dark_mod / (double)total_mod : 0.0;
        out_report->encode_time_us = elapsed_us;
    }

    return SCIQR_OK;
}

int sciqr_get_module(const SciQR_Matrix *qr, int x, int y) {
    if (qr == NULL || x < 0 || x >= qr->size || y < 0 || y >= qr->size) {
        return 0;
    }
    return qr->modules[y * qr->size + x] ? 1 : 0;
}

void sciqr_print_terminal(const SciQR_Matrix *qr, int border, FILE *stream) {
    if (qr == NULL || stream == NULL || qr->size <= 0) {
        return;
    }
    if (border < 0) {
        border = 0;
    }
    /* High-contrast black-on-white ANSI block so QR scans cleanly on dark & light terminals */
    int total = qr->size + border * 2;
    for (int y = -border; y < qr->size + border; y += 2) {
        fputs("\x1b[30;47m", stream);
        for (int x = -border; x < qr->size + border; x++) {
            int top = sciqr_get_module(qr, x, y);
            int bot = (y + 1 < total - border) ? sciqr_get_module(qr, x, y + 1) : 0;
            if (top && bot) {
                fputs("\xe2\x96\x88", stream); /* █ */
            } else if (top && !bot) {
                fputs("\xe2\x96\x80", stream); /* ▀ */
            } else if (!top && bot) {
                fputs("\xe2\x96\x84", stream); /* ▄ */
            } else {
                fputc(' ', stream);
            }
        }
        fputs("\x1b[0m\n", stream);
    }
}

const char *sciqr_status_str(int status) {
    switch (status) {
        case SCIQR_OK: return "OK";
        case SCIQR_ERR_INVALID_ARG: return "Invalid argument";
        case SCIQR_ERR_DATA_TOO_LONG: return "Payload exceeds QR code capacity";
        case SCIQR_ERR_IO: return "I/O error";
        case SCIQR_ERR_ALLOC: return "Memory allocation failed";
        default: return "Unknown error";
    }
}

const char *sciqr_version_str(void) {
    return SCIQR_VERSION_STR;
}

const char *sciqr_ec_name(int ec_level) {
    static const char *NAMES[4] = {"L", "M", "Q", "H"};
    if (ec_level < 0 || ec_level > 3) {
        return "?";
    }
    return NAMES[ec_level];
}

const char *sciqr_mode_name(int mode) {
    switch (mode) {
        case SCIQR_MODE_AUTO: return "Auto";
        case SCIQR_MODE_NUMERIC: return "Numeric";
        case SCIQR_MODE_ALPHANUMERIC: return "Alphanumeric";
        case SCIQR_MODE_BYTE: return "Byte";
        default: return "?";
    }
}
