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

#endif
