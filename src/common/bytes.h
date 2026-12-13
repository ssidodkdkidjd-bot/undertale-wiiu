/* Little-endian bounds-checked reader for GameMaker data files. */
#ifndef DW_BYTES_H
#define DW_BYTES_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef struct {
    const uint8_t *data;
    size_t size;
} Buf;

static inline int bk_in(const Buf *b, uint32_t off, uint32_t n) {
    return off <= b->size && n <= b->size - off;
}
static inline uint8_t bk_u8(const Buf *b, uint32_t off) {
    return bk_in(b, off, 1) ? b->data[off] : 0;
}
static inline uint16_t bk_u16(const Buf *b, uint32_t off) {
    if (!bk_in(b, off, 2)) return 0;
    return (uint16_t)(b->data[off] | ((uint16_t)b->data[off + 1] << 8));
}
static inline int16_t bk_i16(const Buf *b, uint32_t off) {
    return (int16_t)bk_u16(b, off);
}
static inline uint32_t bk_u32(const Buf *b, uint32_t off) {
    if (!bk_in(b, off, 4)) return 0;
    return (uint32_t)b->data[off] | ((uint32_t)b->data[off + 1] << 8) |
           ((uint32_t)b->data[off + 2] << 16) | ((uint32_t)b->data[off + 3] << 24);
}
static inline int32_t bk_i32(const Buf *b, uint32_t off) {
    return (int32_t)bk_u32(b, off);
}
static inline uint64_t bk_u64(const Buf *b, uint32_t off) {
    return (uint64_t)bk_u32(b, off) | ((uint64_t)bk_u32(b, off + 4) << 32);
}
static inline double bk_f64(const Buf *b, uint32_t off) {
    uint64_t u = bk_u64(b, off);
    double d;
    memcpy(&d, &u, 8);
    return d;
}
/* signed 24-bit (used by branch offsets) */
static inline int32_t bk_i24(const Buf *b, uint32_t off) {
    uint32_t u = (uint32_t)b->data[off] | ((uint32_t)bk_u8(b, off + 1) << 8) |
                 ((uint32_t)bk_u8(b, off + 2) << 16);
    if (u & 0x800000u) u |= 0xFF000000u;
    return (int32_t)u;
}

#endif
