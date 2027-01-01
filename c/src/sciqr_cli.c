#define _POSIX_C_SOURCE 200809L

#include "sciqr.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef enum InputMode {
    INPUT_MODE_AUTO = 0,
    INPUT_MODE_INLINE = 1,
    INPUT_MODE_METADATA = 2,
    INPUT_MODE_RAW = 3,
    INPUT_MODE_TRUNCATE = 4
} InputMode;

typedef struct CliConfig {
    const char *input;
    const char *explicit_type; /* NULL, "text", "url", "file" */
    const char *output_path;
    int ec_level;
    int scale;
    int border;
    int mask;
    InputMode input_mode;
    uint8_t fg_r, fg_g, fg_b;
    uint8_t bg_r, bg_g, bg_b;
    int no_open;
    int no_ascii;
    int json_out;
} CliConfig;

static void print_usage(const char *prog) {
    fprintf(stderr,
        "sciqr v%s — Scientific QR Code Generator (ISO C17)\n"
        "\n"
        "Usage:\n"
        "  %s [options] <input>       URL, text string, file path, or '-' for stdin\n"
        "  %s [options] --text <str>  Encode literal text\n"
        "  %s [options] --url <url>   Encode URL\n"
        "  %s [options] --file <path> Read and encode file\n"
        "\n"
        "Options:\n"
        "  -o, --output <path>        Output PNG path (default: <stem>_qr.png or qr_output.png)\n"
        "  -e, --ec <L|M|Q|H>         Error correction level (default: M)\n"
        "  -s, --scale <px>           Pixels per module (default: 10)\n"
        "  -b, --border <modules>     Quiet zone width in modules (default: 4)\n"
        "  -m, --mask <0..7>          Force mask pattern (default: auto-optimal)\n"
        "  --mode <auto|inline|metadata|raw|truncate>\n"
        "                             Strategy for files/images (default: auto)\n"
        "  --fg <RRGGBB>              Foreground hex color (default: 000000)\n"
        "  --bg <RRGGBB>              Background hex color (default: FFFFFF)\n"
        "  --no-open                  Do not open generated PNG image viewer\n"
        "  --no-ascii                 Do not print Unicode QR preview to terminal\n"
        "  --json                     Print machine-readable JSON diagnostics\n"
        "  -h, --help                 Show this help message\n",
        sciqr_version_str(), prog, prog, prog, prog);
}

static int parse_hex_color(const char *hex, uint8_t *r, uint8_t *g, uint8_t *b) {
    if (hex == NULL) {
        return -1;
    }
    if (hex[0] == '#') {
        hex++;
    }
    if (strlen(hex) != 6) {
        return -1;
    }
    unsigned int rv = 0, gv = 0, bv = 0;
    if (sscanf(hex, "%2x%2x%2x", &rv, &gv, &bv) != 3) {
        return -1;
    }
    for (int i = 0; i < 6; i++) {
        if (!isxdigit((unsigned char)hex[i])) {
            return -1;
        }
    }
    *r = (uint8_t)rv;
    *g = (uint8_t)gv;
    *b = (uint8_t)bv;
    return 0;
}

static int parse_ec(const char *s) {
    if (s == NULL || s[0] == '\0' || s[1] != '\0') {
        return -1;
    }
    switch (toupper((unsigned char)s[0])) {
        case 'L': return SCIQR_ECC_LOW;
        case 'M': return SCIQR_ECC_MEDIUM;
        case 'Q': return SCIQR_ECC_QUARTILE;
        case 'H': return SCIQR_ECC_HIGH;
        default: return -1;
    }
}

static int str_ends_with_ci(const char *s, const char *suffix) {
    size_t slen = strlen(s);
    size_t suflen = strlen(suffix);
    if (suflen > slen) {
        return 0;
    }
    const char *tail = s + (slen - suflen);
    for (size_t i = 0; i < suflen; i++) {
        if (tolower((unsigned char)tail[i]) != tolower((unsigned char)suffix[i])) {
            return 0;
        }
    }
    return 1;
}

static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static int file_exists_regular(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) {
        return 0;
    }
    return S_ISREG(st.st_mode) ? 1 : 0;
}

static uint8_t *read_all_stream(FILE *fp, size_t *out_len) {
    size_t cap = 8192;
    size_t len = 0;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (buf == NULL) {
        return NULL;
    }
    for (;;) {
        if (len + 4096 > cap) {
            if (cap > (size_t)64 * 1024 * 1024) {
                free(buf);
                return NULL;
            }
            cap *= 2;
            uint8_t *tmp = (uint8_t *)realloc(buf, cap);
            if (tmp == NULL) {
                free(buf);
                return NULL;
            }
            buf = tmp;
        }
        size_t n = fread(buf + len, 1u, cap - len, fp);
        len += n;
        if (n == 0) {
            if (ferror(fp)) {
                free(buf);
                return NULL;
            }
            break;
        }
    }
    *out_len = len;
    return buf;
}

static uint8_t *read_entire_file(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return NULL;
    }
    uint8_t *buf = read_all_stream(fp, out_len);
    fclose(fp);
    return buf;
}

static const char *detect_image_mime(const char *path, const uint8_t *data, size_t len) {
    if (len >= 8 && memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0) {
        return "image/png";
    }
    if (len >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) {
        return "image/jpeg";
    }
    if (len >= 6 && (memcmp(data, "GIF87a", 6) == 0 || memcmp(data, "GIF89a", 6) == 0)) {
        return "image/gif";
    }
    if (len >= 12 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WEBP", 4) == 0) {
        return "image/webp";
    }
    if (len >= 2 && data[0] == 'B' && data[1] == 'M') {
        return "image/bmp";
    }
    if (len >= 4 && ((memcmp(data, "II*\x00", 4) == 0) || (memcmp(data, "MM\x00*", 4) == 0))) {
        return "image/tiff";
    }
    if (str_ends_with_ci(path, ".svg")) {
        return "image/svg+xml";
    }
    if (str_ends_with_ci(path, ".png")) return "image/png";
    if (str_ends_with_ci(path, ".jpg") || str_ends_with_ci(path, ".jpeg")) return "image/jpeg";
    if (str_ends_with_ci(path, ".gif")) return "image/gif";
    if (str_ends_with_ci(path, ".webp")) return "image/webp";
    if (str_ends_with_ci(path, ".bmp")) return "image/bmp";
    if (str_ends_with_ci(path, ".tif") || str_ends_with_ci(path, ".tiff")) return "image/tiff";
    return NULL;
}

static void probe_image_dims(const uint8_t *data, size_t len, int *w, int *h) {
    *w = 0;
    *h = 0;
    /* PNG IHDR */
    if (len >= 24 && memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0) {
        *w = (int)(((uint32_t)data[16] << 24) | ((uint32_t)data[17] << 16) |
                   ((uint32_t)data[18] << 8) | data[19]);
        *h = (int)(((uint32_t)data[20] << 24) | ((uint32_t)data[21] << 16) |
                   ((uint32_t)data[22] << 8) | data[23]);
        return;
    }
    /* GIF */
    if (len >= 10 && (memcmp(data, "GIF87a", 6) == 0 || memcmp(data, "GIF89a", 6) == 0)) {
        *w = (int)(data[6] | ((uint32_t)data[7] << 8));
        *h = (int)(data[8] | ((uint32_t)data[9] << 8));
        return;
    }
    /* BMP */
    if (len >= 26 && data[0] == 'B' && data[1] == 'M') {
        *w = (int)((uint32_t)data[18] | ((uint32_t)data[19] << 8) |
                   ((uint32_t)data[20] << 16) | ((uint32_t)data[21] << 24));
        *h = abs((int)((int32_t)((uint32_t)data[22] | ((uint32_t)data[23] << 8) |
                                 ((uint32_t)data[24] << 16) | ((uint32_t)data[25] << 24))));
        return;
    }
    /* JPEG SOF scan */
    if (len >= 4 && data[0] == 0xFF && data[1] == 0xD8) {
        size_t pos = 2;
        while (pos + 9 < len) {
            if (data[pos] != 0xFF) {
                pos++;
                continue;
            }
            uint8_t marker = data[pos + 1];
            if (marker == 0xFF) {
                pos++;
                continue;
            }
            if (marker == 0xD9 || marker == 0xDA) {
                break;
            }
            size_t seg_len = ((size_t)data[pos + 2] << 8) | data[pos + 3];
            if (seg_len < 2 || pos + 2 + seg_len > len) {
                break;
            }
            if (marker == 0xC0 || marker == 0xC1 || marker == 0xC2) {
                if (pos + 9 < len) {
                    *h = (int)(((uint32_t)data[pos + 5] << 8) | data[pos + 6]);
                    *w = (int)(((uint32_t)data[pos + 7] << 8) | data[pos + 8]);
                }
                return;
            }
            pos += 2 + seg_len;
        }
    }
}

static size_t base64_encoded_len(size_t in_len) {
    return ((in_len + 2u) / 3u) * 4u;
}

static void base64_encode(const uint8_t *in, size_t in_len, char *out) {
    static const char B64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i = 0, j = 0;
    while (i < in_len) {
        uint32_t a = in[i++];
        uint32_t b = (i < in_len) ? in[i++] : 0u;
        uint32_t c = (i < in_len) ? in[i++] : 0u;
        uint32_t triple = (a << 16) | (b << 8) | c;
        out[j++] = B64[(triple >> 18) & 0x3Fu];
        out[j++] = B64[(triple >> 12) & 0x3Fu];
        out[j++] = (i > in_len + 1u) ? '=' : B64[(triple >> 6) & 0x3Fu];
        out[j++] = (i > in_len) ? '=' : B64[triple & 0x3Fu];
    }
    out[j] = '\0';
}

static char *extract_url_shortcut(const uint8_t *raw, size_t len, const char *path) {
    char *text = (char *)malloc(len + 1u);
    if (text == NULL) {
        return NULL;
    }
    memcpy(text, raw, len);
    text[len] = '\0';

    if (str_ends_with_ci(path, ".url")) {
        const char *p = text;
        while (*p != '\0') {
            while (*p == '\r' || *p == '\n') p++;
            if (strncmp(p, "URL=", 4) == 0 || strncmp(p, "url=", 4) == 0) {
                p += 4;
                const char *end = p;
                while (*end != '\0' && *end != '\r' && *end != '\n') end++;
                size_t ulen = (size_t)(end - p);
                char *url = (char *)malloc(ulen + 1u);
                if (url != NULL) {
                    memcpy(url, p, ulen);
                    url[ulen] = '\0';
                }
                free(text);
                return url;
            }
            while (*p != '\0' && *p != '\n') p++;
        }
    } else if (str_ends_with_ci(path, ".webloc")) {
        const char *s = strstr(text, "<string>");
        if (s != NULL) {
            s += 8;
            const char *e = strstr(s, "</string>");
            if (e != NULL && e > s) {
                size_t ulen = (size_t)(e - s);
                char *url = (char *)malloc(ulen + 1u);
                if (url != NULL) {
                    memcpy(url, s, ulen);
                    url[ulen] = '\0';
                }
                free(text);
                return url;
            }
        }
    }
    free(text);
    return NULL;
}

static void json_escape_print(FILE *fp, const char *s) {
    fputc('"', fp);
    for (const char *p = s; *p != '\0'; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"') fputs("\\\"", fp);
        else if (c == '\\') fputs("\\\\", fp);
        else if (c == '\n') fputs("\\n", fp);
        else if (c == '\r') fputs("\\r", fp);
        else if (c == '\t') fputs("\\t", fp);
        else if (c < 0x20) fprintf(fp, "\\u%04x", c);
        else fputc((int)c, fp);
    }
    fputc('"', fp);
}

static void json_escape_buf(const char *src, char *dst, size_t dst_cap) {
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j + 2 < dst_cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            if (j + 3 >= dst_cap) break;
            dst[j++] = '\\';
            dst[j++] = (char)c;
        } else if (c >= 0x20 && c < 0x7F) {
            dst[j++] = (char)c;
        }
    }
    dst[j] = '\0';
}

static void derive_default_output(const char *input, int is_file, char *out, size_t out_cap) {
    if (!is_file || strcmp(input, "-") == 0) {
        snprintf(out, out_cap, "qr_output.png");
        return;
    }
    const char *bn = base_name(input);
    const char *dot = strrchr(bn, '.');
    size_t stem_len = (dot != NULL && dot > bn) ? (size_t)(dot - bn) : strlen(bn);
    if (stem_len > out_cap - 10u) {
        stem_len = out_cap - 10u;
    }
    memcpy(out, bn, stem_len);
    snprintf(out + stem_len, out_cap - stem_len, "_qr.png");
}

static void open_image_viewer(const char *path) {
#if defined(__APPLE__)
    const char *opener = "open";
#else
    const char *opener = "xdg-open";
#endif
    pid_t pid = fork();
    if (pid == 0) {
        char *const args[] = {(char *)opener, (char *)path, NULL};
        execvp(opener, args);
        _exit(127);
    } else if (pid > 0) {
        int status = 0;
        (void)waitpid(pid, &status, 0);
    }
}

int main(int argc, char **argv) {
    CliConfig cfg = {
        .input = NULL,
        .explicit_type = NULL,
        .output_path = NULL,
        .ec_level = SCIQR_ECC_MEDIUM,
        .scale = 10,
        .border = 4,
        .mask = -1,
        .input_mode = INPUT_MODE_AUTO,
        .fg_r = 0, .fg_g = 0, .fg_b = 0,
        .bg_r = 255, .bg_g = 255, .bg_b = 255,
        .no_open = 0,
        .no_ascii = 0,
        .json_out = 0,
    };

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if ((strcmp(arg, "-o") == 0 || strcmp(arg, "--output") == 0) && i + 1 < argc) {
            cfg.output_path = argv[++i];
        } else if ((strcmp(arg, "-e") == 0 || strcmp(arg, "--ec") == 0) && i + 1 < argc) {
            int ec = parse_ec(argv[++i]);
            if (ec < 0) {
                fprintf(stderr, "Error: invalid EC level '%s' (expected L, M, Q, or H)\n", argv[i]);
                return 2;
            }
            cfg.ec_level = ec;
        } else if ((strcmp(arg, "-s") == 0 || strcmp(arg, "--scale") == 0) && i + 1 < argc) {
            cfg.scale = atoi(argv[++i]);
            if (cfg.scale < 1 || cfg.scale > 100) {
                fprintf(stderr, "Error: scale must be in 1..100\n");
                return 2;
            }
        } else if ((strcmp(arg, "-b") == 0 || strcmp(arg, "--border") == 0) && i + 1 < argc) {
            cfg.border = atoi(argv[++i]);
            if (cfg.border < 0 || cfg.border > 32) {
                fprintf(stderr, "Error: border must be in 0..32\n");
                return 2;
            }
        } else if ((strcmp(arg, "-m") == 0 || strcmp(arg, "--mask") == 0) && i + 1 < argc) {
            cfg.mask = atoi(argv[++i]);
            if (cfg.mask < 0 || cfg.mask > 7) {
                fprintf(stderr, "Error: mask must be in 0..7\n");
                return 2;
            }
        } else if (strcmp(arg, "--mode") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            if (strcmp(m, "auto") == 0) cfg.input_mode = INPUT_MODE_AUTO;
            else if (strcmp(m, "inline") == 0) cfg.input_mode = INPUT_MODE_INLINE;
            else if (strcmp(m, "metadata") == 0) cfg.input_mode = INPUT_MODE_METADATA;
            else if (strcmp(m, "raw") == 0) cfg.input_mode = INPUT_MODE_RAW;
            else if (strcmp(m, "truncate") == 0) cfg.input_mode = INPUT_MODE_TRUNCATE;
            else {
                fprintf(stderr, "Error: unknown mode '%s'\n", m);
                return 2;
            }
        } else if (strcmp(arg, "--fg") == 0 && i + 1 < argc) {
            if (parse_hex_color(argv[++i], &cfg.fg_r, &cfg.fg_g, &cfg.fg_b) != 0) {
                fprintf(stderr, "Error: invalid foreground color '%s'\n", argv[i]);
                return 2;
            }
        } else if (strcmp(arg, "--bg") == 0 && i + 1 < argc) {
            if (parse_hex_color(argv[++i], &cfg.bg_r, &cfg.bg_g, &cfg.bg_b) != 0) {
                fprintf(stderr, "Error: invalid background color '%s'\n", argv[i]);
                return 2;
            }
        } else if (strcmp(arg, "--text") == 0 && i + 1 < argc) {
            cfg.explicit_type = "text";
            cfg.input = argv[++i];
        } else if (strcmp(arg, "--url") == 0 && i + 1 < argc) {
            cfg.explicit_type = "url";
            cfg.input = argv[++i];
        } else if (strcmp(arg, "--file") == 0 && i + 1 < argc) {
            cfg.explicit_type = "file";
            cfg.input = argv[++i];
        } else if (strcmp(arg, "--no-open") == 0) {
            cfg.no_open = 1;
        } else if (strcmp(arg, "--no-ascii") == 0) {
            cfg.no_ascii = 1;
        } else if (strcmp(arg, "--json") == 0) {
            cfg.json_out = 1;
        } else if (strcmp(arg, "-") == 0) {
            cfg.input = "-";
        } else if (arg[0] == '-' && arg[1] != '\0') {
            fprintf(stderr, "Error: unknown option '%s'\n", arg);
            print_usage(argv[0]);
            return 2;
        } else {
            cfg.input = arg;
        }
    }

    if (cfg.input == NULL) {
        print_usage(argv[0]);
        return 2;
    }

    int max_cap = sciqr_max_byte_capacity(SCIQR_MAX_VERSION, cfg.ec_level);
    uint8_t *owned_raw = NULL;
    uint8_t *owned_payload = NULL;
    const uint8_t *payload = NULL;
    size_t payload_len = 0;
    size_t orig_len = 0;
    int is_file = 0;
    const char *input_kind = "text";
    const char *strategy = "exact";
    char note_buf[512] = "";
    char sha_hex[65];

    if (strcmp(cfg.input, "-") == 0) {
        owned_raw = read_all_stream(stdin, &orig_len);
        if (owned_raw == NULL) {
            fprintf(stderr, "Error: failed reading stdin\n");
            return 1;
        }
        payload = owned_raw;
        payload_len = orig_len;
        input_kind = "stdin";
        sciqr_sha256_hex(owned_raw, orig_len, sha_hex);
    } else if (cfg.explicit_type != NULL &&
               (strcmp(cfg.explicit_type, "text") == 0 || strcmp(cfg.explicit_type, "url") == 0)) {
        orig_len = strlen(cfg.input);
        payload = (const uint8_t *)cfg.input;
        payload_len = orig_len;
        input_kind = cfg.explicit_type;
        sciqr_sha256_hex(payload, orig_len, sha_hex);
    } else if ((cfg.explicit_type != NULL && strcmp(cfg.explicit_type, "file") == 0) ||
               file_exists_regular(cfg.input)) {
        is_file = 1;
        owned_raw = read_entire_file(cfg.input, &orig_len);
        if (owned_raw == NULL) {
            fprintf(stderr, "Error: cannot read file '%s': %s\n", cfg.input, strerror(errno));
            return 1;
        }
        sciqr_sha256_hex(owned_raw, orig_len, sha_hex);

        const char *bn = base_name(cfg.input);
        char esc_bn[256];
        json_escape_buf(bn, esc_bn, sizeof(esc_bn));

        const char *mime = detect_image_mime(cfg.input, owned_raw, orig_len);
        if (str_ends_with_ci(cfg.input, ".url") || str_ends_with_ci(cfg.input, ".webloc")) {
            char *url = extract_url_shortcut(owned_raw, orig_len, cfg.input);
            if (url != NULL) {
                owned_payload = (uint8_t *)url;
                payload = owned_payload;
                payload_len = strlen(url);
                input_kind = "url";
                strategy = "url-extracted";
            } else {
                payload = owned_raw;
                payload_len = orig_len;
                input_kind = "file";
            }
        } else if (mime != NULL) {
            input_kind = "image";
            if (cfg.input_mode == INPUT_MODE_RAW) {
                payload = owned_raw;
                payload_len = orig_len;
                strategy = "raw-bytes";
            } else if (cfg.input_mode == INPUT_MODE_METADATA) {
                int w = 0, h = 0;
                probe_image_dims(owned_raw, orig_len, &w, &h);
                owned_payload = (uint8_t *)malloc(1024u);
                if (owned_payload == NULL) {
                    free(owned_raw);
                    return 1;
                }
                int n = snprintf((char *)owned_payload, 1024u,
                    "{\"type\":\"image\",\"file\":\"%s\",\"mime\":\"%s\",\"width\":%d,\"height\":%d,\"bytes\":%zu,\"sha256\":\"%s\"}",
                    esc_bn, mime, w, h, orig_len, sha_hex);
                payload = owned_payload;
                payload_len = (size_t)n;
                strategy = "metadata";
            } else {
                /* AUTO or INLINE: try Data URI if it fits in chosen EC capacity */
                size_t uri_len = 5u + strlen(mime) + 8u + base64_encoded_len(orig_len);
                if (uri_len <= (size_t)max_cap) {
                    owned_payload = (uint8_t *)malloc(uri_len + 1u);
                    if (owned_payload == NULL) {
                        free(owned_raw);
                        return 1;
                    }
                    int prefix_n = snprintf((char *)owned_payload, uri_len + 1u, "data:%s;base64,", mime);
                    base64_encode(owned_raw, orig_len, (char *)owned_payload + prefix_n);
                    payload = owned_payload;
                    payload_len = (size_t)prefix_n + base64_encoded_len(orig_len);
                    strategy = "inline-data-uri";
                } else {
                    int w = 0, h = 0;
                    probe_image_dims(owned_raw, orig_len, &w, &h);
                    owned_payload = (uint8_t *)malloc(1024u);
                    if (owned_payload == NULL) {
                        free(owned_raw);
                        return 1;
                    }
                    int n = snprintf((char *)owned_payload, 1024u,
                        "{\"type\":\"image\",\"file\":\"%s\",\"mime\":\"%s\",\"width\":%d,\"height\":%d,\"bytes\":%zu,\"sha256\":\"%s\"}",
                        esc_bn, mime, w, h, orig_len, sha_hex);
                    payload = owned_payload;
                    payload_len = (size_t)n;
                    strategy = "metadata-fallback";
                    snprintf(note_buf, sizeof(note_buf),
                        "Image Data URI (%zu B) exceeds EC-%s max capacity (%d B); encoded provenance metadata JSON. "
                        "Use 'sciqr-py' for adaptive Pillow image compression into an inline QR Data URI.",
                        uri_len, sciqr_ec_name(cfg.ec_level), max_cap);
                }
            }
        } else {
            input_kind = "text-file";
            if (cfg.input_mode == INPUT_MODE_METADATA) {
                owned_payload = (uint8_t *)malloc(1024u);
                if (owned_payload == NULL) {
                    free(owned_raw);
                    return 1;
                }
                int n = snprintf((char *)owned_payload, 1024u,
                    "{\"type\":\"file\",\"file\":\"%s\",\"bytes\":%zu,\"sha256\":\"%s\"}",
                    esc_bn, orig_len, sha_hex);
                payload = owned_payload;
                payload_len = (size_t)n;
                strategy = "metadata";
            } else if (cfg.input_mode == INPUT_MODE_TRUNCATE && orig_len > (size_t)max_cap) {
                const char *suffix = "...[truncated]";
                size_t slen = strlen(suffix);
                size_t keep = (size_t)max_cap > slen ? (size_t)max_cap - slen : 0u;
                owned_payload = (uint8_t *)malloc(keep + slen + 1u);
                if (owned_payload == NULL) {
                    free(owned_raw);
                    return 1;
                }
                if (keep > 0) memcpy(owned_payload, owned_raw, keep);
                memcpy(owned_payload + keep, suffix, slen);
                payload = owned_payload;
                payload_len = keep + slen;
                strategy = "truncated";
            } else {
                payload = owned_raw;
                payload_len = orig_len;
                strategy = "exact";
            }
        }
    } else {
        orig_len = strlen(cfg.input);
        payload = (const uint8_t *)cfg.input;
        payload_len = orig_len;
        if (strncmp(cfg.input, "http://", 7) == 0 ||
            strncmp(cfg.input, "https://", 8) == 0 ||
            strncmp(cfg.input, "ftp://", 6) == 0 ||
            strncmp(cfg.input, "mailto:", 7) == 0 ||
            strncmp(cfg.input, "doi:", 4) == 0) {
            input_kind = "url";
        } else {
            input_kind = "text";
        }
        sciqr_sha256_hex(payload, orig_len, sha_hex);
    }

    SciQR_Options opts = {
        .ec_level = cfg.ec_level,
        .min_version = 1,
        .max_version = SCIQR_MAX_VERSION,
        .mask = cfg.mask,
        .mode = SCIQR_MODE_AUTO,
    };

    SciQR_Matrix qr;
    SciQR_Report rep;
    int rc = sciqr_encode(payload, payload_len, &opts, &qr, &rep);
    if (rc != SCIQR_OK) {
        fprintf(stderr, "Error: %s (payload=%zu bytes, EC-%s max=%d bytes)\n",
                sciqr_status_str(rc), payload_len, sciqr_ec_name(cfg.ec_level), max_cap);
        if (rc == SCIQR_ERR_DATA_TOO_LONG && is_file) {
            fprintf(stderr, "Hint: retry with --mode metadata, --mode truncate, or lower EC (-e L).\n");
        }
        free(owned_payload);
        free(owned_raw);
        return 1;
    }

    char out_buf[1024];
    const char *out_path = cfg.output_path;
    if (out_path == NULL) {
        derive_default_output(cfg.input, is_file, out_buf, sizeof(out_buf));
        out_path = out_buf;
    }

    SciQR_PngOptions png_opts = {
        .scale = cfg.scale,
        .border = cfg.border,
        .fg_r = cfg.fg_r, .fg_g = cfg.fg_g, .fg_b = cfg.fg_b,
        .bg_r = cfg.bg_r, .bg_g = cfg.bg_g, .bg_b = cfg.bg_b,
    };

    rc = sciqr_write_png_file(&qr, out_path, &png_opts);
    if (rc != SCIQR_OK) {
        fprintf(stderr, "Error: failed writing PNG '%s': %s\n", out_path, sciqr_status_str(rc));
        free(owned_payload);
        free(owned_raw);
        return 1;
    }

    if (cfg.json_out) {
        fputs("{\n", stdout);
        fputs("  \"output\": ", stdout); json_escape_print(stdout, out_path); fputs(",\n", stdout);
        fputs("  \"input_kind\": ", stdout); json_escape_print(stdout, input_kind); fputs(",\n", stdout);
        fputs("  \"strategy\": ", stdout); json_escape_print(stdout, strategy); fputs(",\n", stdout);
        fprintf(stdout, "  \"original_bytes\": %zu,\n", orig_len);
        fprintf(stdout, "  \"encoded_bytes\": %zu,\n", payload_len);
        fputs("  \"sha256\": ", stdout); json_escape_print(stdout, sha_hex); fputs(",\n", stdout);
        fprintf(stdout, "  \"version\": %d,\n", rep.version);
        fprintf(stdout, "  \"size\": %d,\n", rep.size);
        fputs("  \"ec_level\": ", stdout); json_escape_print(stdout, sciqr_ec_name(rep.ec_level)); fputs(",\n", stdout);
        fputs("  \"mode\": ", stdout); json_escape_print(stdout, sciqr_mode_name(rep.mode)); fputs(",\n", stdout);
        fprintf(stdout, "  \"mask\": %d,\n", rep.mask);
        fprintf(stdout, "  \"mask_penalties\": [%d, %d, %d, %d, %d, %d, %d, %d],\n",
                rep.mask_penalties[0], rep.mask_penalties[1], rep.mask_penalties[2], rep.mask_penalties[3],
                rep.mask_penalties[4], rep.mask_penalties[5], rep.mask_penalties[6], rep.mask_penalties[7]);
        fprintf(stdout, "  \"data_codewords\": %d,\n", rep.data_codewords);
        fprintf(stdout, "  \"ec_codewords\": %d,\n", rep.ec_codewords);
        fprintf(stdout, "  \"total_codewords\": %d,\n", rep.total_codewords);
        fprintf(stdout, "  \"num_blocks\": %d,\n", rep.num_blocks);
        fprintf(stdout, "  \"capacity_bytes\": %d,\n", rep.capacity_bytes);
        fprintf(stdout, "  \"dark_ratio\": %.6f,\n", rep.dark_ratio);
        fprintf(stdout, "  \"encode_time_us\": %.2f,\n", rep.encode_time_us);
        fputs("  \"note\": ", stdout); json_escape_print(stdout, note_buf); fputs("\n", stdout);
        fputs("}\n", stdout);
    } else {
        if (!cfg.no_ascii) {
            fputc('\n', stdout);
            sciqr_print_terminal(&qr, cfg.border > 2 ? 2 : cfg.border, stdout);
            fputc('\n', stdout);
        }
        printf("SciQR v%s Report\n", sciqr_version_str());
        printf("  Input Kind  : %s (%s)\n", input_kind, strategy);
        printf("  Payload     : %zu B encoded (original: %zu B)\n", payload_len, orig_len);
        printf("  SHA-256     : %s\n", sha_hex);
        printf("  QR Spec     : Version %d (%dx%d), EC-%s, Mode=%s, Mask=%d (penalty=%d)\n",
               rep.version, rep.size, rep.size, sciqr_ec_name(rep.ec_level),
               sciqr_mode_name(rep.mode), rep.mask, rep.mask_penalties[rep.mask]);
        printf("  Codewords   : %d data + %d EC = %d total (%d RS blocks)\n",
               rep.data_codewords, rep.ec_codewords, rep.total_codewords, rep.num_blocks);
        printf("  Density     : %.1f%% dark (%d/%d modules), Encode=%.1f us\n",
               rep.dark_ratio * 100.0, rep.dark_modules, rep.total_modules, rep.encode_time_us);
        printf("  Output PNG  : %s\n", out_path);
        if (note_buf[0] != '\0') {
            printf("  Note        : %s\n", note_buf);
        }
    }

    if (!cfg.no_open) {
        open_image_viewer(out_path);
    }

    free(owned_payload);
    free(owned_raw);
    return 0;
}
