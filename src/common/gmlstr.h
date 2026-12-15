/* Pure string helpers for GML builtins, kept header-only so host tests can
   exercise them without a VM. */
#ifndef GMLSTR_H
#define GMLSTR_H

#include <stddef.h>

/* string_upper: the public manual says it only detects the 26 English
   letters A-Z, so every other byte passes through unchanged. */
static inline void gml_ascii_upper(char *s) {
    for (; *s; s++)
        if (*s >= 'a' && *s <= 'z') *s = (char)(*s - 'a' + 'A');
}

/* string_length counts UTF-8 code points, not encoded bytes or grapheme
   clusters. On malformed input, fail without returning a partial length. */
static inline int gml_utf8_length(const char *s, size_t *out) {
    const unsigned char *p = (const unsigned char *)s;
    size_t n = 0;
    while (*p) {
        unsigned char lead = *p++;
        unsigned int tails = 0;
        if (lead < 0x80) tails = 0;
        else if (lead >= 0xC2 && lead <= 0xDF) tails = 1;
        else if (lead >= 0xE0 && lead <= 0xEF) tails = 2;
        else if (lead >= 0xF0 && lead <= 0xF4) tails = 3;
        else return -1;
        for (unsigned int i = 0; i < tails; ++i) {
            unsigned char next = *p;
            if (next < 0x80 || next > 0xBF) return -1;
            if (i == 0 && ((lead == 0xE0 && next < 0xA0) ||
                           (lead == 0xED && next > 0x9F) ||
                           (lead == 0xF0 && next < 0x90) ||
                           (lead == 0xF4 && next > 0x8F))) return -1;
            ++p;
        }
        ++n;
    }
    *out = n;
    return 0;
}

#endif
