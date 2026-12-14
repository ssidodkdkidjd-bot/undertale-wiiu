/* Minimal PNG reader for embedded GMS 1.x texture pages: non-interlaced
   8-bit RGB/RGBA, zlib/deflate IDAT, all five scanline filters
   (RFC 2083). No gamma, palette, interlace or 16-bit support; those are
   rejected explicitly. */
#ifndef GML_PNG_H
#define GML_PNG_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t width, height;
    uint8_t *rgba; /* width*height*4, row-major */
} PngImage;

/* Returns 0 on success, nonzero on a malformed or unsupported file. */
int png_decode_rgba(const uint8_t *data, size_t size, PngImage *out);
void png_image_free(PngImage *img);

#endif
