#include "png.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16
        | (uint32_t)p[2] << 8 | p[3];
}

static int paeth(int a, int b, int c) {
    int p = a + b - c;
    int pa = p > a ? p - a : a - p;
    int pb = p > b ? p - b : b - p;
    int pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

int png_decode_rgba(const uint8_t *d, size_t n, PngImage *out) {
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    memset(out, 0, sizeof *out);
    if (!d || n < 8 || memcmp(d, sig, 8))
        return -1;
    uint32_t width = 0, height = 0;
    int depth = -1, color = -1, interlace = -1, got_ihdr = 0;
    uint8_t *idat = NULL;
    size_t idat_len = 0;
    for (size_t off = 8; off + 12 <= n;) {
        uint32_t len = be32(d + off);
        if (len > n - off - 12)
            goto fail;
        const uint8_t *tag = d + off + 4;
        const uint8_t *body = d + off + 8;
        if (!memcmp(tag, "IHDR", 4)) {
            if (len != 13 || got_ihdr)
                goto fail;
            width = be32(body);
            height = be32(body + 4);
            depth = body[8];
            color = body[9];
            interlace = body[12];
            if (!width || !height || width > 4096 || height > 4096)
                goto fail;
            got_ihdr = 1;
        } else if (!memcmp(tag, "IDAT", 4)) {
            uint8_t *grown = realloc(idat, idat_len + len);
            if (!grown)
                goto fail;
            idat = grown;
            memcpy(idat + idat_len, body, len);
            idat_len += len;
        } else if (!memcmp(tag, "IEND", 4)) {
            break;
        }
        off += 12 + len;
    }
    if (!got_ihdr || !idat || depth != 8 || interlace != 0
        || (color != 6 && color != 2))
        goto fail;
    const uint32_t bpp = color == 6 ? 4 : 3;
    const size_t stride = (size_t)width * bpp;
    const size_t raw_len = (stride + 1) * (size_t)height;
    uint8_t *raw = malloc(raw_len);
    if (!raw)
        goto fail;
    uLongf have = raw_len;
    if (uncompress(raw, &have, idat, idat_len) != Z_OK || have != raw_len) {
        free(raw);
        goto fail;
    }
    free(idat);
    idat = NULL;
    uint8_t *rgba = malloc((size_t)width * height * 4);
    if (!rgba) {
        free(raw);
        goto fail;
    }
    /* Unfilter scanlines, then expand to RGBA. */
    uint8_t *prior = calloc(stride ? stride : 1, 1);
    uint8_t *line = malloc(stride);
    if (!prior || !line) {
        free(prior);
        free(line);
        free(raw);
        free(rgba);
        goto fail;
    }
    for (uint32_t y = 0; y < height; y++) {
        const uint8_t filter = raw[y * (stride + 1)];
        const uint8_t *src = raw + y * (stride + 1) + 1;
        if (filter > 4) {
            free(prior);
            free(line);
            free(raw);
            free(rgba);
            goto fail;
        }
        for (size_t x = 0; x < stride; x++) {
            int a = x >= bpp ? line[x - bpp] : 0;
            int b = prior[x];
            int c = x >= bpp ? prior[x - bpp] : 0;
            int v = src[x];
            switch (filter) {
            case 1: v += a; break;
            case 2: v += b; break;
            case 3: v += (a + b) / 2; break;
            case 4: v += paeth(a, b, c); break;
            default: break;
            }
            line[x] = (uint8_t)v;
        }
        uint8_t *dst = rgba + (size_t)y * width * 4;
        for (uint32_t x = 0; x < width; x++) {
            dst[x * 4 + 0] = line[x * bpp + 0];
            dst[x * 4 + 1] = line[x * bpp + 1];
            dst[x * 4 + 2] = line[x * bpp + 2];
            dst[x * 4 + 3] = bpp == 4 ? line[x * bpp + 3] : 255;
        }
        memcpy(prior, line, stride);
    }
    free(prior);
    free(line);
    free(raw);
    out->width = width;
    out->height = height;
    out->rgba = rgba;
    return 0;
fail:
    free(idat);
    return -1;
}

void png_image_free(PngImage *img) {
    free(img->rgba);
    img->rgba = NULL;
}
