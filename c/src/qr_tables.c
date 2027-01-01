#include "sciqr.h"

/* ISO/IEC 18004 Table 9: Error correction codewords per block.
 * Indexed by [ec_level][version], where ec_level is:
 *   0 = L (~7%), 1 = M (~15%), 2 = Q (~25%), 3 = H (~30%)
 */
static const int8_t ECC_CODEWORDS_PER_BLOCK[4][41] = {
    /* L */
    {-1,  7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28,
         28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
    /* M */
    {-1, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26,
         26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28},
    /* Q */
    {-1, 13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26, 30,
         28, 30, 30, 30, 30, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
    /* H */
    {-1, 17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26, 28,
         30, 24, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
};

/* ISO/IEC 18004 Table 9: Total number of error correction blocks. */
static const int8_t NUM_ERROR_CORRECTION_BLOCKS[4][41] = {
    /* L */
    {-1,  1,  1,  1,  1,  1,  2,  2,  2,  2,  4,  4,  4,  4,  4,  6,  6,  6,  6,  7,  8,
          8,  9,  9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25},
    /* M */
    {-1,  1,  1,  1,  2,  2,  4,  4,  4,  5,  5,  5,  8,  9,  9, 10, 10, 11, 13, 14, 16,
         17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49},
    /* Q */
    {-1,  1,  1,  2,  2,  4,  4,  6,  6,  8,  8,  8, 10, 12, 16, 12, 17, 16, 18, 21, 20,
         23, 23, 25, 27, 29, 34, 34, 35, 38, 40, 43, 45, 48, 51, 53, 56, 59, 62, 65, 68},
    /* H */
    {-1,  1,  1,  2,  4,  4,  4,  5,  6,  8,  8, 11, 11, 16, 16, 18, 16, 19, 21, 25, 25,
         25, 34, 30, 32, 35, 37, 40, 42, 45, 48, 51, 54, 57, 60, 63, 66, 70, 74, 77, 81},
};

int sciqr_ecc_codewords_per_block(int version, int ec_level) {
    if (version < 1 || version > SCIQR_MAX_VERSION || ec_level < 0 || ec_level > 3) {
        return -1;
    }
    return (int)ECC_CODEWORDS_PER_BLOCK[ec_level][version];
}

int sciqr_num_ec_blocks(int version, int ec_level) {
    if (version < 1 || version > SCIQR_MAX_VERSION || ec_level < 0 || ec_level > 3) {
        return -1;
    }
    return (int)NUM_ERROR_CORRECTION_BLOCKS[ec_level][version];
}

int sciqr_raw_modules(int version) {
    if (version < 1 || version > SCIQR_MAX_VERSION) {
        return -1;
    }
    int size = 17 + 4 * version;
    int result = size * size - 192 - 31 - 2 * (size - 16);
    if (version >= 7) {
        result -= 36;
    }
    if (version >= 2) {
        int num_align = version / 7 + 2;
        result -= 25 * (num_align * num_align - 3) - 10 * (num_align - 2);
    }
    return result;
}

int sciqr_data_codewords(int version, int ec_level) {
    if (version < 1 || version > SCIQR_MAX_VERSION || ec_level < 0 || ec_level > 3) {
        return -1;
    }
    int raw_cw = sciqr_raw_modules(version) / 8;
    int ec_per_block = ECC_CODEWORDS_PER_BLOCK[ec_level][version];
    int num_blocks = NUM_ERROR_CORRECTION_BLOCKS[ec_level][version];
    return raw_cw - ec_per_block * num_blocks;
}

int sciqr_max_byte_capacity(int version, int ec_level) {
    int data_cw = sciqr_data_codewords(version, ec_level);
    if (data_cw < 0) {
        return -1;
    }
    int header_bits = 4 + (version <= 9 ? 8 : 16);
    int usable_bits = data_cw * 8 - header_bits;
    return usable_bits / 8;
}

int sciqr_alignment_positions(int version, int out_pos[7]) {
    if (version < 1 || version > SCIQR_MAX_VERSION || out_pos == NULL) {
        return 0;
    }
    if (version == 1) {
        return 0;
    }
    int num_align = version / 7 + 2;
    int step = (version == 32) ? 26 : ((version * 4 + num_align * 2 + 1) / (num_align * 2 - 2)) * 2;
    int pos = version * 4 + 10;
    for (int i = num_align - 1; i >= 1; i--) {
        out_pos[i] = pos;
        pos -= step;
    }
    out_pos[0] = 6;
    return num_align;
}
